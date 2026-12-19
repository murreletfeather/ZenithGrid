"""装配 MCP Server 和公开的工具组。"""

from mcp.server import MCPServer
from mcp.server.mcpserver.exceptions import ToolError

from .host.gui_dispatch import ToolRejected
from .tools import geometry, history, models


def create_server(requests, session_access):
    mcp = MCPServer("ZenithGrid")

    async def invoke(operation, *args):
        try:
            return await requests.submit(operation, *args)
        except ToolRejected as error:
            raise ToolError(str(error)) from None

    models.register(mcp, invoke, session_access)
    geometry.register(mcp, invoke, session_access)
    history.register(mcp, invoke, session_access)
    return mcp
