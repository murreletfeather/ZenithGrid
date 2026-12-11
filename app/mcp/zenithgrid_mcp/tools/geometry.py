"""几何 Feature 工具。"""

import math

from mcp.server.mcpserver.exceptions import ToolError

from ..host.gui_dispatch import ToolRejected


def register(mcp, invoke, session_access):
    @mcp.tool()
    async def create_box(
        length_x: float, length_y: float, length_z: float,
        origin_x: float = 0, origin_y: float = 0, origin_z: float = 0,
    ) -> dict[str, int]:
        """Create an undoable box in a new model in the current ZenithGrid window."""
        origin = (origin_x, origin_y, origin_z)
        lengths = (length_x, length_y, length_z)
        if not all(map(math.isfinite, origin + lengths)) or min(lengths) <= 0:
            raise ToolError("Coordinates must be finite and all lengths must be positive.")
        return await invoke(_create_box, session_access, origin, lengths)


def _create_box(session_access, origin, lengths):
    session_access.require_idle()
    session = session_access.current()
    if "CreateBox" not in session.feature_names():
        raise ToolRejected("The CreateBox feature is unavailable.")
    before = {model.model_id for model in session.query.list_models()}
    outcome = session.call("CreateBox", *origin, *lengths, 2)
    for model in session.query.list_models():
        if model.model_id in before:
            continue
        components = session.query.component_summaries(model.model_id)
        if len(components) == 1 and components[0].has_geometry:
            if not before:
                session_access.notify_first_model_created()
            return {"model_id": model.model_id, "component_id": components[0].component_id}
    raise ToolRejected(str(outcome or "Box creation failed."))
