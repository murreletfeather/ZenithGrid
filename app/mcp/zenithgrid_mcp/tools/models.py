"""模型与组件查询工具。"""


from ..host.gui_dispatch import ToolRejected


def register(mcp, invoke, session_access):
    @mcp.tool()
    async def list_models() -> dict[str, list[dict]]:
        """List the models and components of the current ZenithGrid window."""
        return await invoke(_list_models, session_access)


    @mcp.tool()
    async def list_components(model_id: int) -> dict[str, object]:
        """List a model's components with their material IDs and available data."""
        return await invoke(_list_components, session_access, model_id)

    @mcp.tool()
    async def inspect_component(component_id: int) -> dict[str, object]:
        """Inspect geometry and mesh topology counts and mesh attribute metadata."""
        return await invoke(_inspect_component, session_access, component_id)


def _list_components(session_access, model_id):
    query = session_access.current().query
    if not query.has_model(model_id):
        raise ToolRejected(f"Unknown model ID: {model_id}")
    return {"model_id": model_id, "components": [
        {"component_id": item.component_id, "name": item.name, "material_id": item.material_id,
         "has_geometry": item.has_geometry, "has_mesh": item.has_mesh}
        for item in query.component_summaries(model_id)
    ]}


def _counts(summary):
    return {"vertex_count": summary.vertex_count, "edge_count": summary.edge_count,
            "face_count": summary.face_count, "solid_count": summary.solid_count}


def _inspect_component(session_access, component_id):
    query = session_access.current().query
    if not query.has_component(component_id):
        raise ToolRejected(f"Unknown component ID: {component_id}")
    geometry = query.geometry_summary(component_id)
    mesh = query.mesh_summary(component_id)
    return {
        "component_id": component_id,
        "geometry": _counts(geometry) if geometry.has_geometry else None,
        "mesh": _counts(mesh) if mesh.has_mesh else None,
        "attributes": [
            {"name": item.name, "element_type": item.type_name, "component_count": item.component_count}
            for item in query.component_attribute_infos(component_id)
        ],
    }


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
