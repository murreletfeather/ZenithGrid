"""组织宿主、MCP Server 和 HTTP 传输的生命周期。"""

import json
import os
from pathlib import Path
import re
import secrets
import site
import sys

from .host.gui_dispatch import GuiRequests
from .host.session import SessionAccess

_service = None


def start(is_model_busy, first_model_created):
    global _service
    if _service is None:
        port = int(os.environ.get("ZENITHGRID_MCP_PORT", "8765"))
        if not 0 <= port <= 65535:
            raise ValueError("ZENITHGRID_MCP_PORT must be in 0..65535.")
        token = os.environ.get("ZENITHGRID_MCP_TOKEN") or secrets.token_urlsafe(32)
        if len(token) > 256 or not re.fullmatch(r"[A-Za-z0-9._~+/-]{16,}=*", token):
            raise ValueError("ZENITHGRID_MCP_TOKEN must be a 16–256 character Bearer credential.")
        deps = str(Path(__file__).resolve().parents[1] / "zenithgrid_mcp_deps")
        if deps not in sys.path:
            site.addsitedir(deps)
            sys.path.remove(deps)
            sys.path.insert(0, deps)
        # 在部署目录进入 sys.path 后再导入依赖 MCP SDK 的模块。
        from .server import create_server
        from .transport import HttpTransport

        requests = GuiRequests()
        session_access = SessionAccess(is_model_busy, first_model_created)
        mcp = create_server(requests, session_access)
        transport = HttpTransport(mcp, port, token)
        try:
            requests.start()
            transport.start()
        except BaseException:
            requests.close()
            transport.stop()
            raise
        _service = (requests, transport)
    return _service[1].url


def stop():
    global _service
    if _service is not None:
        requests, transport = _service
        requests.close()
        transport.stop()
        _service = None


def connection_info():
    """在 ZenithGrid 本机 Python 控制台显示当前连接信息。"""
    if _service is None:
        raise RuntimeError("ZenithGrid MCP is not started.")
    return json.dumps(_service[1].connection_info(), indent=2)
