"""ZenithGrid 内嵌 Python MCP 服务的宿主入口。"""

from .lifecycle import connection_info, start, stop

__all__ = ["connection_info", "start", "stop"]
