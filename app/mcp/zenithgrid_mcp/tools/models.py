"""模型与组件查询工具。"""


def register(mcp, invoke, session_access):
    @mcp.tool()
    async def list_models() -> dict[str, list[dict]]:
        """List the models and components of the current ZenithGrid window."""
        return await invoke(_list_models, session_access)


def _list_models(session_access):
    query = session_access.current().query
    return {"models": [
        {
            "model_id": model.model_id,
            "name": model.name,
            "components": [
                {
                    "component_id": item.component_id,
                    "name": item.name,
                    "has_mesh": item.has_mesh,
                    "has_geometry": item.has_geometry,
                }
                for item in query.component_summaries(model.model_id)
            ],
        }
        for model in query.list_models()
    ]}
