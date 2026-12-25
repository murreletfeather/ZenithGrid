"""把网络请求交给 GUI 定时器执行。"""

import asyncio
from concurrent.futures import Future
from queue import Empty, Full, Queue
from threading import Lock

from precess import app as host


_MIN_DELAY_MS = 20
_MAX_DELAY_MS = 200


class ToolRejected(Exception):
    """可直接反馈给客户端的预期执行拒绝。"""


class GuiRequests:
    """网络线程入队，GUI 定时器执行并返回已序列化的结果。"""

    def __init__(self):
        self._queue = Queue(maxsize=16)
        self._lock = Lock()
        self._closed = False
        self._delay_ms = _MIN_DELAY_MS
        self._timer = None

    def start(self):
        self._timer = host.call_later(self._delay_ms, self._dispatch)

    async def submit(self, operation, *args):
        result = Future()
        with self._lock:
            if self._closed:
                raise ToolRejected("ZenithGrid MCP is shutting down.")
            try:
                self._queue.put_nowait((result, operation, args))
            except Full:
                raise ToolRejected("ZenithGrid MCP is busy. Retry later.") from None

        waiting = asyncio.wrap_future(result)
        try:
            completed, _ = await asyncio.wait((waiting,), timeout=5)
            if not completed and result.cancel():
                raise ToolRejected("ZenithGrid did not start the operation in time.")
            # 已开始的同步模型操作由框架完成。避免把已产生写入的操作报告成可重试超时。
            return await waiting
        except asyncio.CancelledError:
            result.cancel()
            raise

    def _dispatch(self):
        self._timer = None
        try:
            # 只处理本轮开始时的积压，持续入队也能让出 GUI 线程。
            pending = self._queue.qsize()
            self._delay_ms = _MIN_DELAY_MS if pending else min(self._delay_ms * 2, _MAX_DELAY_MS)
            for _ in range(pending):
                try:
                    result, operation, args = self._queue.get_nowait()
                except Empty:
                    break
                if result.set_running_or_notify_cancel():
                    try:
                        result.set_result(operation(*args))
                    except Exception as error:
                        result.set_exception(error)
        finally:
            if not self._closed:
                self.start()

    def close(self):
        with self._lock:
            self._closed = True
        if self._timer is not None:
            host.cancel_call(self._timer)
            self._timer = None
        while True:
            try:
                result, _, _ = self._queue.get_nowait()
            except Empty:
                return
            result.cancel()
