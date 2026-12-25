# precess 绑定冒烟测试：会话生命周期、只读查询、undo 与功能调用 e2e
# 经 ctest 运行（precess_python_smoke），--plugins 传入构建树插件目录。
import argparse
import os
import threading
import time
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--plugins", default="")
args = parser.parse_args()

# Python 3.8 起扩展模块的依赖 DLL 不再经 PATH 解析：先把依赖目录注册进进程 DLL 搜索集
for dll_dir in os.environ.get("PRECESS_DLL_DIRS", "").split(os.pathsep):
    if dll_dir and Path(dll_dir).is_dir():
        os.add_dll_directory(dll_dir)

import precess

# —— 空会话的查询与 undo 状态 ——
session = precess.Session()
query = session.query
assert query.list_models() == []
assert not query.has_model(0)
assert not query.has_component(0)
assert query.model_name(0) is None
assert query.find_model_id_by_component(-1) == -1
assert query.first_mesh_component_id(0) is None

undo_stack = session.undo_stack
assert not undo_stack.can_undo()
assert not undo_stack.can_redo()

# 结构操作对无效 id 抛异常（ModelLayer 既有语义），不产生 undo 记录
try:
    session.remove_model(-1)
    raise AssertionError("expected RuntimeError for invalid model id")
except RuntimeError:
    pass
session.remove_mesh(-1)
assert not undo_stack.can_undo()

# —— 插件装载 + 功能调用 e2e（插件目录缺失时跳过）——
plugins_dir = Path(args.plugins)
if plugins_dir.is_dir():
    session.load_static_plugins()
    session.load_plugins_from_directory(str(plugins_dir))

    names = session.feature_names()
    assert "CreateBox" in names, names
    importer = next(name for name in names if name.startswith("Import."))
    assert session.feature_params(importer)[0]["type"] == "Paths"
    assert "请选择" in session.call(importer, [])

    # 几何功能返回状态文字；创建的组件身份由会话查询取得。
    def created_component_id(operation, query=query):
        before_ids = {component_id for model in query.list_models()
                      for component_id in query.component_ids(model.model_id)}
        result = operation()
        assert isinstance(result, str), result
        after_ids = {component_id for model in query.list_models()
                     for component_id in query.component_ids(model.model_id)}
        new_ids = after_ids - before_ids
        assert len(new_ids) == 1, (result, new_ids)
        return new_ids.pop()

    # 参数自省：确定 call 顺序传参的含义与取值，Combo 带选项清单
    box_params = session.feature_params("CreateBox")
    assert [p["name"] for p in box_params] == ["原点 X", "原点 Y", "原点 Z", "X 方向长度",
                                               "Y 方向长度", "Z 方向长度", "写入目标"]
    assert [p["type"] for p in box_params] == ["Float"] * 6 + ["Combo"]
    assert box_params[-1]["options"] == ["添加到当前 Component", "新建 Component", "新建 Model"]
    # default 为声明默认下标，选项文本单列 options，不重复混在 default 里
    assert box_params[-1]["default"] == 0, box_params[-1]

    # 写入目标 = 新建 Model（Combo 参数下标 6 的选项下标 2）
    assert session.set_parameter("CreateBox", 6, 2)
    component_id = created_component_id(lambda: session.invoke("CreateBox"))

    assert query.has_component(component_id)
    assert query.find_model_id_by_component(component_id) >= 0
    summary = query.geometry_summary(component_id)
    assert summary.has_geometry
    assert summary.face_count == 6 and summary.vertex_count == 8
    assert query.component_name(component_id) == "Box_1"

    # invoke 是操作边界：undo 自动记录，撤销后组件随临时模型一并消失
    assert undo_stack.can_undo()
    undo_stack.undo()
    assert not query.has_component(component_id)
    assert undo_stack.can_redo()
    undo_stack.redo()
    assert query.has_component(component_id)

    # —— call 顺序传参：实参按声明序映射，前缀之外的参数保留当前值 ——
    # 上一步已把"写入目标"设为新建 Model，这里只传前三个 Float（原点）也合法
    kw_component_id = created_component_id(lambda: session.call("CreateBox", 0.0, 0.0, 0.0))
    assert query.geometry_summary(kw_component_id).face_count == 6

    # 完整传参：六个 Float + 末位 Combo 按选项下标（2 = 新建 Model，映射见
    # feature_params 返回的 options 清单）
    sized_component_id = created_component_id(
        lambda: session.call("CreateBox", 10.0, 0.0, 0.0, 4.0, 3.0, 2.0, 2))
    assert query.component_name(sized_component_id) != query.component_name(kw_component_id)

    # 错误路径：未知功能 / 超出声明数量的实参 / Combo 误传非整型
    for bad_call in (
        lambda: session.feature_params("NoSuchFeature"),
        lambda: session.call("NoSuchFeature"),
        lambda: session.call("CreateBox", 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, 2, "多余实参"),
    ):
        try:
            bad_call()
            raise AssertionError("expected ValueError")
        except ValueError:
            pass
    try:
        session.call("CreateBox", 0.0, 0.0, 0.0, 1.0, 1.0, 1.0, "新建 Model")
        raise AssertionError("expected RuntimeError for non-int combo")
    except RuntimeError:
        pass

    # —— 功能元数据自省：与各 handler 的 setup 声明及插件元数据一致 ——
    infos = {info["name"]: info for info in session.feature_infos()}
    assert "CreateBox" in infos and "ExtrudeFace" in infos, sorted(infos)
    # entry_ids 是 FeatureNavigation::addEntry 的入口身份，menu_ids 是入口所属菜单 id
    for feature_name in ("CreateBox", "ExtrudeFace"):
        info = infos[feature_name]
        assert isinstance(info["description"], str) and info["description"], info
        assert info["interactive"] is False, info
        assert isinstance(info["entry_ids"], list) and info["entry_ids"], info
        assert all(isinstance(entry_id, str) for entry_id in info["entry_ids"]), info
        assert feature_name in info["entry_ids"], info
        # 两个入口都挂在几何菜单下（addEntry 的 menu_id）
        assert info["menu_ids"] == ["geometry"], info
        # 仅 setFileType 声明的功能带文件能力，几何功能为 None
        assert info["file_type"] is None, info

    # 文件类功能带文件入口声明（方向词表与 QFeatureSystemAdaptor 一致）
    importer_info = infos[importer]
    assert importer_info["file_type"] is not None, importer_info
    assert importer_info["file_type"]["direction"] == "import", importer_info["file_type"]
    assert importer_info["file_type"]["extensions"], importer_info["file_type"]

    # —— 拉伸面为实体：几何面 Selector 传参与 Job 句柄 ——
    extrude_component_id = created_component_id(lambda: session.invoke("CreateBox"))
    box_summary = query.geometry_summary(extrude_component_id)
    assert box_summary.face_count == 6 and box_summary.solid_count == 1, box_summary

    # 几何局部 id 从 1 起（0 号为保留槽），face_count 即有效局部 id 的上界
    face_ids = [query.resolve_geometry_face_local_id(extrude_component_id, local_id)
                for local_id in range(1, 7)]
    assert all(face_id is not None for face_id in face_ids), face_ids
    assert len(set(face_ids)) == 6, face_ids

    # 截面为 Selector（声明下标 0），方向与长度沿用声明默认值 (0, 0, 1) 与 10
    section = precess.Selection()
    section.ids = [face_ids[0]]
    section.type = "GeometryFace"
    section.component_id = extrude_component_id
    assert session.set_parameter("ExtrudeFace", 0, section)
    job = session.invoke("ExtrudeFace")
    assert isinstance(job, precess.Job), job
    # 裸 Session 无调度器：功能任务同步执行，返回时已是终态
    assert job.terminal is True, job.state
    assert job.state == "Done", (job.state, job.error)
    assert job.name, job.name
    assert job.owner == "ExtrudeFace", job.owner
    # 默认忙碌遮罩；成功的执行未请求取消
    assert job.masked is True, job.masked
    assert job.cancellation_requested is False, job.cancellation_requested

    # 取消只提出请求：终态任务不再迁移，状态保持不变
    job.cancel()
    assert job.state == "Done" and job.terminal is True, job.state

    # Selector 当前值回读为 Selection，与入参同形
    extrude_params = session.feature_params("ExtrudeFace")
    current_section = extrude_params[0]["current"]
    assert isinstance(current_section, precess.Selection), current_section
    assert current_section.ids == [face_ids[0]], current_section
    assert current_section.type == "GeometryFace", current_section
    assert current_section.component_id == extrude_component_id, current_section

    assert extrude_params[0]["selection_modes"] == ["GeometryFace"]
    assert session.feature_params("SplitFace")[1]["selection_modes"] == ["GeometryEdge", "GeometryFace"]
    assert "selection_modes" not in box_params[-1]

    # 修改入参或回读副本都不能绕过 set_parameter 改写已存储的选择。
    section.ids = []
    current_section.component_id = -1
    stored = session.feature_params("ExtrudeFace")[0]["current"]
    assert stored.ids == [face_ids[0]], stored
    assert stored.component_id == extrude_component_id, stored

    # 源面保留、拉伸结果追加到源组件：6 源面 + 6 棱柱面，实体 1 -> 2
    extruded_summary = query.geometry_summary(extrude_component_id)
    assert extruded_summary.solid_count == 2, extruded_summary
    assert extruded_summary.face_count == 12, extruded_summary

    # 未知元素类型名抛 ValueError，错误信息列出 ElementEnum::Type 的全部合法名字
    try:
        precess.Selection().type = "NoSuchElement"
        raise AssertionError("expected ValueError for unknown element type name")
    except ValueError as error:
        for element_name in ("None", "Solid", "Face", "Edge", "Vertex",
                             "GeometrySolid", "GeometryFace", "GeometryEdge", "GeometryVertex",
                             "Component"):
            assert element_name in str(error), (element_name, error)
        assert "Block" not in str(error) and "Group" not in str(error), error
    # 字段类型错误在赋值处即抛 TypeError
    for field, bad_value in (("ids", 17), ("type", 17), ("component_id", "x")):
        try:
            setattr(precess.Selection(), field, bad_value)
            raise AssertionError("expected TypeError for " + field + "=" + repr(bad_value))
        except TypeError:
            pass
    for bad_selector in (17, {"ids": [face_ids[0]], "type": "GeometryFace"}):
        try:
            session.set_parameter("ExtrudeFace", 0, bad_selector)
            raise AssertionError("expected TypeError for " + repr(bad_selector))
        except TypeError:
            pass
    empty_selection = precess.Selection()
    assert empty_selection.ids == [], empty_selection
    assert empty_selection.type == "None", empty_selection
    assert empty_selection.component_id == -1, empty_selection
    kw_section = precess.Selection(ids=[face_ids[0]], type="GeometryFace",
                                   component_id=extrude_component_id)
    assert kw_section.ids == [face_ids[0]], kw_section
    assert kw_section.type == "GeometryFace", kw_section
    assert kw_section.component_id == extrude_component_id, kw_section

    # —— 参数默认值与当前值：feature_params 的 default 与 current 同为类型化值 ——
    params_view = session.feature_params("CreateBox")
    assert all("current" in param for param in params_view), params_view
    assert all(isinstance(param["default"], (int, float)) for param in params_view), params_view
    assert params_view[3]["default"] == 10.0, params_view[3]
    assert all(isinstance(param["current"], (int, float)) for param in params_view), params_view
    assert session.set_parameter("CreateBox", 3, 7.5)
    assert session.feature_params("CreateBox")[3]["current"] == 7.5
    # default 保留声明默认值，不随当前值改变
    assert session.feature_params("CreateBox")[3]["default"] == 10.0
    assert extrude_params[0]["default"] is None, extrude_params[0]

    # —— Button 参数：无值触发器，脚本只读不可设 ——
    measure_params = session.feature_params("MeasurePlugin")
    assert [param["type"] for param in measure_params] == ["Button"], measure_params
    assert measure_params[0]["name"] == "清除", measure_params[0]
    # 载荷为点击计数器，初始 0 次
    assert measure_params[0]["current"] == 0, measure_params[0]
    assert isinstance(measure_params[0]["current"], int), measure_params[0]
    # Button 无值语义：类型转换阶段即拒绝，不落到功能系统、不广播参数事件
    try:
        session.set_parameter("MeasurePlugin", 0, 1)
        raise AssertionError("expected TypeError for Button parameter")
    except TypeError:
        pass

    # —— 同步宿主：任务在调用线程跑完，不留在飞任务 ——
    assert session.current_job is None

    # —— 异步宿主：任务占坑后停在 Running，收尾回调须由脚本泵送回所属线程 ——
    def prepare_extrusion(dispatcher):
        host = precess.Session(dispatcher)
        host.load_static_plugins()
        host.load_plugins_from_directory(str(plugins_dir))
        # CreateBox 同步新建 Model，异步宿主下同样不留任务。
        assert host.set_parameter("CreateBox", 6, 2)
        box_id = created_component_id(lambda: host.invoke("CreateBox"), host.query)
        assert host.current_job is None
        face_ids = [host.query.resolve_geometry_face_local_id(box_id, local_id)
                    for local_id in range(1, 7)]
        assert all(face_id is not None for face_id in face_ids), face_ids
        section = precess.Selection([face_ids[0]], "GeometryFace", box_id)
        assert host.set_parameter("ExtrudeFace", 0, section)
        return host, box_id

    dispatched = []
    async_session, async_box_id = prepare_extrusion(dispatched.append)
    # 任务未到终态时 handler 只回文字，任务身份经 current_job 读取
    assert async_session.invoke("ExtrudeFace") == "正在计算拉伸…"
    running_job = async_session.current_job
    assert isinstance(running_job, precess.Job), running_job
    assert running_job.state == "Running", running_job.state
    assert running_job.terminal is False, running_job
    assert running_job.owner == "ExtrudeFace", running_job.owner
    assert running_job.cancellation_requested is False, running_job

    # 取消只提出请求；收尾未泵送前状态不迁移
    running_job.cancel()
    assert running_job.cancellation_requested is True, running_job
    assert running_job.state == "Running", running_job.state

    # 等 worker 投递收尾回调：等待期间须让出 GIL，worker 才能进入 dispatcher
    deadline = time.time() + 20.0
    while not dispatched and time.time() < deadline:
        time.sleep(0.01)
    assert dispatched, "worker 未投递收尾回调"
    while dispatched:
        dispatched.pop(0)()

    # 取消的任务不提交结果，槽位随之释放
    assert running_job.state == "Cancelled", (running_job.state, running_job.error)
    assert running_job.terminal is True, running_job
    assert running_job.error == "", running_job.error
    assert async_session.current_job is None
    cancelled_summary = async_session.query.geometry_summary(async_box_id)
    assert cancelled_summary.solid_count == 1 and cancelled_summary.face_count == 6, cancelled_summary

    async_session.teardown()

    # dispatcher 等待 stop 发出取消信号，宿主 join 时必须允许 worker 重新获取 GIL。
    def check_shutdown(explicit):
        ready = threading.Event()
        entered = threading.Event()

        def dispatch(callback):
            ready.wait()
            entered.set()
            while not job.cancellation_requested:
                time.sleep(0.001)

        host, _ = prepare_extrusion(dispatch)
        host.invoke("ExtrudeFace")
        job = host.current_job
        ready.set()
        assert entered.wait(5)
        if explicit:
            host.teardown()
        else:
            del host
        assert job.state == "Cancelled", job

    check_shutdown(True)
    check_shutdown(False)

    print("plugin e2e ok")
else:
    print("plugins dir not found, skip feature e2e")

# —— 延时回调契约：app 侧函数收在 precess.app 子模块、由宿主（GUI 侧经
#    pybind11）注册；裸 precess 绑定是单 pyd 扩展模块、无 __path__，不含子模块
#    （同 precess.current 的宿主注入面），宿主未运行时 precess.app 不可 import ——
assert not hasattr(precess, "call_later")
assert not hasattr(precess, "cancel_call")
assert not hasattr(precess, "app")
try:
    import precess.app
    raise AssertionError("expected ModuleNotFoundError for bare runtime (precess.app 由宿主注册)")
except ModuleNotFoundError:
    pass

session.teardown()
print("precess smoke ok")
