"""当前窗口共享的撤销与重做历史。"""


def register(mcp, invoke, session_access):
    @mcp.tool()
    async def undo() -> dict[str, object]:
        """Undo the current window's latest operation, including GUI edits or an active preview."""
        return await invoke(_apply_history, session_access, False)

    @mcp.tool()
    async def redo() -> dict[str, object]:
        """Redo the current window's latest undone operation."""
        return await invoke(_apply_history, session_access, True)


def _apply_history(session_access, redo):
    session_access.require_idle()
    stack = session_access.current().undo_stack
    if redo and stack.scope_active():
        return {"success": False, "status": "active_scope", "label": None}
    label = stack.redo_label() if redo else stack.undo_label()
    success = stack.redo() if redo else stack.undo()
    return {"success": success, "status": "applied" if success else "empty",
            "label": label if success else None}
