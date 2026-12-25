"""只在 GUI 线程使用的会话访问与宿主回调。"""

import precess

from .gui_dispatch import ToolRejected


class SessionAccess:
    def __init__(self, is_model_busy, first_model_created):
        self._is_model_busy = is_model_busy
        self._first_model_created = first_model_created

    def current(self):
        return precess.current

    def require_idle(self):
        if self._is_model_busy():
            raise ToolRejected("The model is busy. Retry after the active job finishes.")

    def notify_first_model_created(self):
        self._first_model_created()
