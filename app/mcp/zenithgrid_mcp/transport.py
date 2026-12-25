"""本机 Streamable HTTP 监听、鉴权与网络线程。"""

import logging
import os
import secrets
import socket
from threading import Thread

from mcp.server.transport_security import TransportSecuritySettings
from starlette.datastructures import Headers
from starlette.responses import PlainTextResponse
from uvicorn import Config, Server

_LOG = logging.getLogger(__name__)
_LOOPBACK = "127.0.0.1"


class HttpTransport:
    def __init__(self, mcp, port, token):
        self._token = token
        # 先完成端口绑定，让启动端同步看到地址占用错误和系统分配的端口。
        self._socket = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            if os.name == "nt":
                self._socket.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            else:
                self._socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            self._socket.bind((_LOOPBACK, port))
            bound_port = self._socket.getsockname()[1]
            authorities = [f"{host}:{bound_port}" for host in (_LOOPBACK, "localhost", "[::1]")]
            self.url = f"http://{authorities[0]}/mcp"
            endpoint = mcp.streamable_http_app(
                json_response=True, stateless_http=True, max_request_body_size=32 * 1024,
                transport_security=TransportSecuritySettings(
                    allowed_hosts=authorities,
                    allowed_origins=[f"http://{authority}" for authority in authorities],
                ),
            )

            async def authenticated(scope, receive, send):
                if scope["type"] == "http":
                    headers = Headers(scope=scope)
                    credentials = headers.getlist("authorization")
                    if len(credentials) != 1 or not secrets.compare_digest(
                        credentials[0].encode("latin-1"), f"Bearer {token}".encode("ascii"),
                    ):
                        response = PlainTextResponse(
                            "Unauthorized", status_code=401, headers={"WWW-Authenticate": "Bearer"},
                        )
                        await response(scope, receive, send)
                        return
                await endpoint(scope, receive, send)

            self._server = Server(Config(
                authenticated, interface="asgi3", lifespan="on", http="h11", ws="none",
                log_config=None, access_log=False, proxy_headers=False,
                timeout_keep_alive=2, timeout_graceful_shutdown=2,
            ))
            self._thread = Thread(target=self._serve, name="ZenithGrid MCP")
        except BaseException:
            self._socket.close()
            raise

    def start(self):
        self._thread.start()

    def _serve(self):
        try:
            self._server.run(sockets=[self._socket])
        except Exception:
            _LOG.exception("ZenithGrid MCP server stopped unexpectedly")
        finally:
            self._socket.close()

    def connection_info(self):
        if not self._thread.is_alive() or not self._server.started:
            raise RuntimeError("ZenithGrid MCP is not listening.")
        return {"url": self.url, "headers": {"Authorization": f"Bearer {self._token}"}}

    def stop(self):
        self._server.should_exit = True
        # join 会释放 GIL，网络线程退出前不进入 CPython 终结流程。
        if self._thread.ident is None:
            self._socket.close()
        else:
            self._thread.join()
