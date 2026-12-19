"""从独立 HTTP 客户端验证 Python MCP 与 GUI 线程的请求交接。"""

from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import sys
from threading import get_ident
import time
from types import ModuleType, SimpleNamespace
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen

sys.path.insert(0, str(Path(sys.argv[1]).resolve()))
owner = get_ident()
callbacks = {}
models = []
state = {"busy": False, "fit_count": 0}


def call_later(_delay, callback):
    assert get_ident() == owner
    callbacks[1] = callback
    return 1


def list_models():
    assert get_ident() == owner
    return list(models)


def create_box(name, *args):
    assert get_ident() == owner
    assert name == "CreateBox" and args == (0, 0, 0, 2, 3, 4, 2)
    models.append(SimpleNamespace(model_id=1, name="box"))
    return "created"


def fit_camera():
    assert get_ident() == owner
    state["fit_count"] += 1


precess = ModuleType("precess")
precess.app = SimpleNamespace(call_later=call_later, cancel_call=callbacks.pop)
precess.current = SimpleNamespace(
    query=SimpleNamespace(
        list_models=list_models,
        has_model=lambda i: i == 1 and bool(models),
        has_component=lambda i: i == 2 and bool(models),
        geometry_summary=lambda _: SimpleNamespace(has_geometry=True, vertex_count=8, edge_count=12, face_count=6, solid_count=1),
        mesh_summary=lambda _: SimpleNamespace(has_mesh=False),
        component_attribute_infos=lambda _: [],
        component_summaries=lambda _: [SimpleNamespace(
            component_id=2, name="box", material_id=7, has_geometry=True, has_mesh=False,
        )],
    ),
    undo_stack=SimpleNamespace(
        scope_active=lambda: False, undo_label=lambda: "box", redo_label=lambda: "box",
        undo=lambda: bool(models and models.pop()), redo=lambda: not models.append(SimpleNamespace(model_id=1)),
    ),
    call=create_box,
    feature_names=lambda: ["CreateBox"],
)
sys.modules["precess"] = precess

import zenithgrid_mcp

os.environ["ZENITHGRID_MCP_PORT"] = "0"
os.environ["ZENITHGRID_MCP_TOKEN"] = "zenithgrid-test-credential"
url = zenithgrid_mcp.start(lambda: state["busy"], fit_camera)


def post(method, params=None, *, headers=None, notification=False):
    body = {"jsonrpc": "2.0", "method": method}
    if not notification:
        body["id"] = 1
    if params is not None:
        body["params"] = params
    request = Request(url, data=json.dumps(body).encode(), headers={
        "Content-Type": "application/json",
        "Accept": "application/json, text/event-stream",
        "MCP-Protocol-Version": "2025-11-25",
        "Authorization": "Bearer zenithgrid-test-credential",
    } | (headers or {}))
    try:
        with urlopen(request, timeout=3) as response:
            content = response.read()
            return response.status, json.loads(content) if content else {}
    except HTTPError as error:
        with error:
            return error.code, {}


def invoke_client():
    for attempt in range(60):
        try:
            assert post("ping", headers={"Authorization": "Bearer wrong"})[0] == 401
            break
        except URLError:
            if attempt == 59:
                raise
            time.sleep(0.05)
    assert post("ping", headers={"Origin": "http://example.invalid"})[0] == 403
    status, initialized = post("initialize", {
        "protocolVersion": "2025-11-25", "capabilities": {},
        "clientInfo": {"name": "test", "version": "1"},
    })
    assert status == 200, (status, initialized)
    assert initialized["result"]["protocolVersion"] == "2025-11-25"
    assert post("notifications/initialized", notification=True)[0] == 202
    status, listed = post("tools/list")
    assert status == 200
    assert {tool["name"] for tool in listed["result"]["tools"]} == {"list_models", "create_box", "list_components", "inspect_component", "undo", "redo"}
    empty = post("tools/call", {"name": "list_models"})[1]["result"]
    assert empty.get("structuredContent") == {"models": []}, empty

    args = {"name": "create_box", "arguments": {"length_x": 2, "length_y": 3, "length_z": 4}}
    invalid_args = {"name": "create_box", "arguments": args["arguments"] | {"length_x": 0}}
    invalid = post("tools/call", invalid_args)[1]["result"]
    assert invalid["isError"] and "lengths must be positive" in invalid["content"][0]["text"]
    assert not models
    state["busy"] = True
    rejected = post("tools/call", args)[1]["result"]
    assert rejected["isError"] and "The model is busy" in rejected["content"][0]["text"]
    state["busy"] = False
    assert not models
    assert post("tools/call", args)[1]["result"]["structuredContent"] == {"model_id": 1, "component_id": 2}
    assert post("tools/call", {"name": "list_models"})[1]["result"]["structuredContent"]["models"][0]["model_id"] == 1


    def call(name, **arguments):
        return post("tools/call", {"name": name, "arguments": arguments})[1]["result"]

    assert call("list_components", model_id=1)["structuredContent"]["components"][0]["material_id"] == 7
    detail = call("inspect_component", component_id=2)["structuredContent"]
    assert detail["geometry"]["face_count"] == 6 and detail["mesh"] is None
    assert call("inspect_component", component_id=3)["isError"]
    assert call("list_components", model_id=3)["isError"]
    state["busy"] = True
    for name in ("undo", "redo"):
        assert "busy" in call(name)["content"][0]["text"]
    state["busy"] = False
    assert call("undo")["structuredContent"] == {"success": True, "status": "applied", "label": "box"}
    assert call("undo")["structuredContent"]["status"] == "empty"
    assert call("redo")["structuredContent"]["success"]


try:
    with ThreadPoolExecutor(1) as client:
        result = client.submit(invoke_client)
        while not result.done():
            callback = callbacks.pop(1, None)
            if callback:
                callback()
            time.sleep(0.01)
        result.result()
    assert state["fit_count"] == 1
    assert json.loads(zenithgrid_mcp.connection_info())["url"] == url
finally:
    zenithgrid_mcp.stop()
assert not callbacks
try:
    post("ping")
except URLError:
    pass
else:
    raise AssertionError("MCP remained reachable after shutdown")
