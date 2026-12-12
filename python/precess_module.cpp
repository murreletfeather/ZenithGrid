/**
 * @file precess_module.cpp
 * @brief precess Python 绑定模块：会话层（Session/SessionQuery/UndoStack）与功能调用
 *
 * 只绑定会话层稳定接口：脚本经 query 做只读查询、经结构操作入口与
 * FeatureSystem invoke 修改模型（invoke 为操作边界，undo/flush 由框架处理），
 * 不直接暴露 ModelLayer 写路径。渲染数据视图（MeshDataVtk/GeometryDataVtk）
 * 与 Qt 相关设施不在绑定范围内。
 */
#include "Session.h"

#include "Core.h"
#include "FeatureInfo.h"
#include "FeatureParams.h"
#include "FeatureSystem.h"
#include "Job.h"
#include "JobRunner.h"
#include "Selection.h"
#include "SessionQuery.h"
#include "UndoStack.h"

#include <pybind11/functional.h>
#include <pybind11/pybind11.h>
#include <pybind11/stl.h>

#include <algorithm>
#include <any>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <typeinfo>

namespace py = pybind11;
using namespace session;

namespace {

// 功能执行结果的类型擦除值 -> Python 对象（覆盖 FeatureHandler 的常用返回类型）
py::object anyToPython(const std::any& value)
{
    if (!value.has_value())
        return py::none();
    if (value.type() == typeid(std::string))
        return py::cast(std::any_cast<std::string>(value));
    if (value.type() == typeid(long long))
        return py::cast(std::any_cast<long long>(value));
    if (value.type() == typeid(int))
        return py::cast(std::any_cast<int>(value));
    if (value.type() == typeid(double))
        return py::cast(std::any_cast<double>(value));
    if (value.type() == typeid(bool))
        return py::cast(std::any_cast<bool>(value));
    if (value.type() == typeid(std::vector<double>))
        return py::cast(std::any_cast<const std::vector<double>&>(value));
    if (value.type() == typeid(std::shared_ptr<systems::job::Job>)) {
        const std::shared_ptr<systems::job::Job>& job = std::any_cast<const std::shared_ptr<systems::job::Job>&>(value);
        // 空指针表示任务未创建（执行器拒绝或准备失败），不回传悬空句柄
        if (!job)
            return py::none();
        return py::cast(job);
    }
    return py::none();
}

// 参数类型枚举的展示名（与 private_ArgTypeEnum.h 的枚举一致）
std::string argTypeName(ArgTypeEnum type)
{
    switch (type) {
    case ArgTypeEnum::None:
        return "None";
    case ArgTypeEnum::Int:
        return "Int";
    case ArgTypeEnum::Float:
        return "Float";
    case ArgTypeEnum::Text:
        return "Text";
    case ArgTypeEnum::Bool:
        return "Bool";
    case ArgTypeEnum::Path:
        return "Path";
    case ArgTypeEnum::Paths:
        return "Paths";
    case ArgTypeEnum::Combo:
        return "Combo";
    case ArgTypeEnum::Selector:
        return "Selector";
    case ArgTypeEnum::Button:
        return "Button";
    }
    return "Unknown";
}

// Selector 的元素类型名：Python 侧按名字传参，名字与 ElementEnum::Type 一一对应
struct ElementTypeEntry {
    std::string_view name;
    ElementEnum::Type type;
};

const ElementTypeEntry elementTypeTable[] {
    { "None", ElementEnum::None },
    { "Solid", ElementEnum::Solid },
    { "Face", ElementEnum::Face },
    { "Edge", ElementEnum::Edge },
    { "Vertex", ElementEnum::Vertex },
    { "Block", ElementEnum::Block },
    { "Group", ElementEnum::Group },
    { "GeometrySolid", ElementEnum::GeometrySolid },
    { "GeometryFace", ElementEnum::GeometryFace },
    { "GeometryEdge", ElementEnum::GeometryEdge },
    { "GeometryVertex", ElementEnum::GeometryVertex },
    { "Component", ElementEnum::Component },
};

// 名字 -> 元素类型；未知名字返回空
std::optional<ElementEnum::Type> elementTypeFromName(std::string_view name)
{
    for (const ElementTypeEntry& entry : elementTypeTable) {
        if (entry.name == name)
            return entry.type;
    }
    return std::nullopt;
}

// 元素类型 -> 名字，用于回读参数当前值；表未覆盖时为 "Unknown"
std::string elementTypeName(ElementEnum::Type type)
{
    for (const ElementTypeEntry& entry : elementTypeTable) {
        if (entry.type == type)
            return std::string(entry.name);
    }
    return "Unknown";
}

// 全部合法名字，用于错误提示
std::string elementTypeNameList()
{
    std::string names;
    for (const ElementTypeEntry& entry : elementTypeTable) {
        if (!names.empty())
            names += "、";
        names += std::string(entry.name);
    }
    return names;
}

// 任务状态的展示名（与 JobState 枚举一致）
std::string jobStateName(systems::job::JobState state)
{
    switch (state) {
    case systems::job::JobState::Running:
        return "Running";
    case systems::job::JobState::Committing:
        return "Committing";
    case systems::job::JobState::Done:
        return "Done";
    case systems::job::JobState::Failed:
        return "Failed";
    case systems::job::JobState::Cancelled:
        return "Cancelled";
    }
    return "Unknown";
}

// 文件操作方向名（与 FileDirection 枚举一致；词表与 QFeatureSystemAdaptor 的文件入口一致）
std::string fileDirectionName(systems::feature::FileDirection direction)
{
    switch (direction) {
    case systems::feature::FileDirection::Import:
        return "import";
    case systems::feature::FileDirection::Export:
        return "export";
    }
    return "Unknown";
}

// Combo 选项解析：content 形如 "选项1,选项2|默认下标"（与 SideBar.qml 同约定），
// 供 feature_params 自省暴露下标到选项文本的映射
std::vector<std::string> comboOptions(const core::ArgType& type)
{
    std::vector<std::string> options;
    std::string content = type.content;
    const auto pipe = content.find('|');
    if (pipe != std::string::npos)
        content.resize(pipe);
    std::size_t begin = 0;
    while (true) {
        const auto comma = content.find(',', begin);
        if (comma == std::string::npos) {
            options.push_back(content.substr(begin));
            break;
        }
        options.push_back(content.substr(begin, comma - begin));
        begin = comma + 1;
    }
    return options;
}

// 按参数声明类型把 Python 值转换为 ArgObject（与 QFeatureSystemAdaptor::setParameter 同约定）
core::ArgObject pythonToArgObject(const core::ArgType& type, py::handle value)
{
    switch (type.type) {
    case ArgTypeEnum::Int:
        return core::ArgObject::create<ArgTypeEnum::Int>(value.cast<long long>());
    case ArgTypeEnum::Float:
        return core::ArgObject::create<ArgTypeEnum::Float>(value.cast<double>());
    case ArgTypeEnum::Text:
        return core::ArgObject::create<ArgTypeEnum::Text>(value.cast<std::string>());
    case ArgTypeEnum::Bool:
        return core::ArgObject::create<ArgTypeEnum::Bool>(value.cast<bool>());
    case ArgTypeEnum::Path:
        return core::ArgObject::create<ArgTypeEnum::Path>(std::filesystem::u8path(value.cast<std::string>()));
    case ArgTypeEnum::Paths: {
        core::ArgTypeT<ArgTypeEnum::Paths> paths;
        for (const auto& path : value.cast<std::vector<std::string>>())
            paths.push_back(std::filesystem::u8path(path));
        return core::ArgObject::create<ArgTypeEnum::Paths>(std::move(paths));
    }
    case ArgTypeEnum::Combo:
        // Combo 按选项下标设置（下标到选项文本的映射经 feature_params 自省查询）
        return core::ArgObject::create<ArgTypeEnum::Combo>(value.cast<int>());
    case ArgTypeEnum::Selector: {
        // Selector 由 dict 描述：ids（list[int]）、type（元素类型名）、component_id（可选）
        if (!py::isinstance<py::dict>(value))
            throw py::type_error("参数 \"" + type.name + "\" 需要 dict{ids, type, component_id?}");
        const py::dict source = py::reinterpret_borrow<py::dict>(value);
        if (!source.contains("ids"))
            throw py::type_error("参数 \"" + type.name + "\" 缺少 \"ids\"（list[int]）");
        const py::object raw_ids = source["ids"];
        if (!py::isinstance<py::list>(raw_ids))
            throw py::type_error("参数 \"" + type.name + "\" 的 \"ids\" 必须是 list[int]");
        auto selection = std::make_shared<Selection>();
        for (const py::handle raw_id : py::reinterpret_borrow<py::list>(raw_ids)) {
            if (!py::isinstance<py::int_>(raw_id))
                throw py::type_error("参数 \"" + type.name + "\" 的 \"ids\" 元素必须是 int");
            selection->ids.push_back(raw_id.cast<Index>());
        }
        if (!source.contains("type"))
            throw py::type_error("参数 \"" + type.name + "\" 缺少 \"type\"（str）");
        const py::object raw_element = source["type"];
        if (!py::isinstance<py::str>(raw_element))
            throw py::type_error("参数 \"" + type.name + "\" 的 \"type\" 必须是 str");
        // 只校验名字合法：允许集合由功能 handler 决定，不按 content 过滤
        const std::string element_name = raw_element.cast<std::string>();
        const std::optional<ElementEnum::Type> element_type = elementTypeFromName(element_name);
        if (!element_type)
            throw py::value_error("参数 \"" + type.name + "\" 的 \"type\" 未知：" + element_name + "；合法名字为 " + elementTypeNameList());
        selection->type = *element_type;
        if (source.contains("component_id")) {
            const py::object raw_component = source["component_id"];
            if (!py::isinstance<py::int_>(raw_component))
                throw py::type_error("参数 \"" + type.name + "\" 的 \"component_id\" 必须是 int");
            selection->component_id = raw_component.cast<Index>();
        }
        return core::ArgObject::create<ArgTypeEnum::Selector>(std::move(selection));
    }
    default:
        throw py::type_error("参数 \"" + type.name + "\" 的类型暂不支持从 Python 设置");
    }
}

// 参数当前值 -> Python 对象：按声明类型从 ArgObject 取回原始值；
// None 表示尚未选择（Selector 空指针）或声明为 None 型，取不到时同样为空
py::object argObjectToPython(const core::ArgType& type, const core::ArgObject& object)
{
    switch (type.type) {
    case ArgTypeEnum::Int:
        if (const auto* value = object.get<ArgTypeEnum::Int>())
            return py::cast(*value);
        break;
    case ArgTypeEnum::Float:
        if (const auto* value = object.get<ArgTypeEnum::Float>())
            return py::cast(*value);
        break;
    case ArgTypeEnum::Text:
        if (const auto* value = object.get<ArgTypeEnum::Text>())
            return py::cast(*value);
        break;
    case ArgTypeEnum::Bool:
        if (const auto* value = object.get<ArgTypeEnum::Bool>())
            return py::cast(*value);
        break;
    case ArgTypeEnum::Path:
        if (const auto* value = object.get<ArgTypeEnum::Path>())
            return py::cast(core::pathUtf8(*value));
        break;
    case ArgTypeEnum::Paths:
        if (const auto* value = object.get<ArgTypeEnum::Paths>()) {
            py::list paths;
            for (const std::filesystem::path& path : *value)
                paths.append(core::pathUtf8(path));
            return paths;
        }
        break;
    case ArgTypeEnum::Combo:
        if (const auto* value = object.get<ArgTypeEnum::Combo>())
            return py::cast(*value);
        break;
    case ArgTypeEnum::Selector:
        // 与 set_parameter 接受的 dict 同形；空指针表示尚未选择
        if (const auto* value = object.get<ArgTypeEnum::Selector>()) {
            if (!*value)
                return py::none();
            py::dict selection;
            selection["ids"] = (*value)->ids;
            selection["type"] = elementTypeName((*value)->type);
            selection["component_id"] = (*value)->component_id;
            return selection;
        }
        break;
    case ArgTypeEnum::Button:
        if (const auto* value = object.get<ArgTypeEnum::Button>())
            return py::cast(*value);
        break;
    case ArgTypeEnum::None:
        break;
    }
    return py::none();
}

} // namespace

PYBIND11_MODULE(precess, m)
{
    m.doc() = "PreCess 会话层绑定：模型查询、结构操作、undo 与功能调用（无 Qt 依赖）；"
              "功能调用按声明顺序传参 call(feature, *args)，参数含义经 feature_params 自省";

    // —— 查询结果结构体（只读视图）——
    py::class_<ModelSummary>(m, "ModelSummary")
        .def_readonly("model_id", &ModelSummary::model_id)
        .def_readonly("name", &ModelSummary::name)
        .def_readonly("component_count", &ModelSummary::component_count)
        .def("__repr__", [](const ModelSummary& s) {
            return "ModelSummary(model_id=" + std::to_string(s.model_id) + ", name='" + s.name + "')";
        });

    py::class_<ComponentSummary>(m, "ComponentSummary")
        .def_readonly("component_id", &ComponentSummary::component_id)
        .def_readonly("name", &ComponentSummary::name)
        .def_readonly("has_mesh", &ComponentSummary::has_mesh)
        .def_readonly("has_geometry", &ComponentSummary::has_geometry)
        .def_readonly("material_id", &ComponentSummary::material_id);

    py::class_<MeshSummary>(m, "MeshSummary")
        .def_readonly("has_mesh", &MeshSummary::has_mesh)
        .def_readonly("vertex_count", &MeshSummary::vertex_count)
        .def_readonly("edge_count", &MeshSummary::edge_count)
        .def_readonly("face_count", &MeshSummary::face_count)
        .def_readonly("solid_count", &MeshSummary::solid_count);

    py::class_<GeometrySummary>(m, "GeometrySummary")
        .def_readonly("has_geometry", &GeometrySummary::has_geometry)
        .def_readonly("vertex_count", &GeometrySummary::vertex_count)
        .def_readonly("edge_count", &GeometrySummary::edge_count)
        .def_readonly("face_count", &GeometrySummary::face_count)
        .def_readonly("solid_count", &GeometrySummary::solid_count);

    py::class_<AttributeInfo>(m, "AttributeInfo")
        .def_readonly("name", &AttributeInfo::name)
        .def_readonly("display_name", &AttributeInfo::display_name)
        .def_readonly("type", &AttributeInfo::type)
        .def_readonly("type_name", &AttributeInfo::type_name)
        .def_readonly("attr_type", &AttributeInfo::attr_type)
        .def_readonly("component_count", &AttributeInfo::component_count);

    // —— 只读查询 ——
    py::class_<SessionQuery>(m, "SessionQuery")
        .def("list_models", &SessionQuery::listModels)
        .def("component_summaries", &SessionQuery::componentSummaries)
        .def("mesh_summary", &SessionQuery::meshSummary)
        .def("geometry_summary", &SessionQuery::geometrySummary)
        .def("component_attribute_infos", &SessionQuery::componentAttributeInfos)
        .def("component_ids", &SessionQuery::componentIds)
        .def("first_mesh_component_id", &SessionQuery::firstMeshComponentId)
        .def("find_model_id_by_component", &SessionQuery::findModelIdByComponent)
        .def("has_model", &SessionQuery::hasModel)
        .def("has_component", &SessionQuery::hasComponent)
        .def("model_name", &SessionQuery::modelName)
        .def("component_name", &SessionQuery::componentName)
        .def("point_global_id", &SessionQuery::pointGlobalId)
        .def("find_edge_by_endpoints", &SessionQuery::findEdgeByEndpoints)
        .def("geometry_edge_mapped_point_ids", &SessionQuery::geometryEdgeMappedPointIds)
        .def("resolve_geometry_face_local_id", &SessionQuery::resolveGeometryFaceLocalId)
        .def("resolve_geometry_edge_local_id", &SessionQuery::resolveGeometryEdgeLocalId)
        .def("resolve_geometry_vertex_local_id", &SessionQuery::resolveGeometryVertexLocalId)
        .def("resolve_geometry_solid_local_id", &SessionQuery::resolveGeometrySolidLocalId);

    // —— undo 栈 ——
    py::class_<UndoStack>(m, "UndoStack")
        .def("can_undo", &UndoStack::canUndo)
        .def("can_redo", &UndoStack::canRedo)
        .def("undo_label", [](const UndoStack& s) { return s.undoLabel().value_or(std::string()); })
        .def("redo_label", [](const UndoStack& s) { return s.redoLabel().value_or(std::string()); })
        .def("undo", &UndoStack::undo)
        .def("redo", &UndoStack::redo)
        .def("scope_active", &UndoStack::scopeActive);

    // —— 异步任务句柄（状态迁移仅由执行器推进，此处只读）——
    py::class_<systems::job::Job, std::shared_ptr<systems::job::Job>>(m, "Job",
        "功能任务句柄：状态迁移仅由执行器推进，脚本只读状态")
        .def_property_readonly("name", [](const systems::job::Job& job) -> std::string { return job.name(); }, "任务名")
        .def_property_readonly("owner", [](const systems::job::Job& job) -> std::string { return job.owner(); }, "发起任务的功能名")
        .def_property_readonly("state", [](const systems::job::Job& job) { return jobStateName(job.state()); },
            "Running / Committing / Done / Failed / Cancelled")
        .def_property_readonly("error", [](const systems::job::Job& job) -> std::string { return job.error(); },
            "终态错误文本；非失败任务为空串")
        .def_property_readonly("terminal", [](const systems::job::Job& job) { return systems::job::isTerminal(job.state()); },
            "是否已到终态")
        .def_property_readonly("cancellation_requested", [](const systems::job::Job& job) { return job.isCancellationRequested(); },
            "是否已提出取消请求")
        .def_property_readonly("masked", [](const systems::job::Job& job) { return job.masked(); }, "是否以忙碌遮罩展示")
        .def("cancel", [](systems::job::Job& job) { job.cancel(); },
            "请求取消（线程安全）：任务体在下次心跳感知；不代表任务已退出或模型占用已释放，提交已开始时不再生效")
        .def("__repr__", [](const systems::job::Job& job) {
            const systems::job::JobState state = job.state();
            return "Job(name='" + job.name() + "', state='" + jobStateName(state) + "', terminal="
                + (systems::job::isTerminal(state) ? "True" : "False") + ")"; });

    // —— 会话 ——
    py::class_<Session>(m, "Session")
        .def(py::init<>())
        // 异步宿主：dispatcher 把执行器的收尾回调投递回所属线程（构造线程）
        .def(py::init([](std::function<void(std::function<void()>)> dispatcher) {
                 return std::make_unique<Session>(nullptr, std::move(dispatcher));
             }),
             py::arg("dispatcher"),
             "异步宿主会话：dispatcher(callback) 收下执行器的收尾回调并由脚本泵送回本线程；"
             "不给 dispatcher 时功能任务在调用线程同步执行")
        .def_property_readonly("query", &Session::query, py::return_value_policy::reference_internal)
        .def_property_readonly("undo_stack", &Session::undoStack, py::return_value_policy::reference_internal)
        // 在飞任务句柄：异步宿主下 invoke 只回文字，任务身份经此读取
        .def_property_readonly("current_job", [](Session& s) -> py::object {
            systems::job::JobRunner* runner = s.jobRunner();
            if (!runner)
                return py::none();
            std::shared_ptr<systems::job::Job> job = runner->currentJob();
            if (!job)
                return py::none();
            return py::cast(job);
        }, "当前在飞任务（Running/Committing）；无在飞任务或同步宿主时为 None")
        .def("load_static_plugins", &Session::loadStaticPlugins)
        .def("load_plugins_from_directory", [](Session& s, const std::string& plugin_dir) { s.loadPluginsFromDirectory(std::filesystem::path(plugin_dir)); }, py::arg("plugin_dir"), "扫描目录装载动态插件（str，UTF-8）")
        .def("remove_model", &Session::removeModel)
        .def("remove_component", &Session::removeComponent)
        .def("remove_mesh", &Session::removeMesh)
        .def("remove_geometry", &Session::removeGeometry)
        .def("teardown", &Session::teardown)
        // 功能调用：invoke 是操作边界（undo 自动记录 + 通知 flush）
        .def("feature_names", [](Session& s) {
            std::vector<std::string> names;
            for (const systems::feature::FeatureInfo* info : s.featureSystem().getFeatureInfos())
                names.push_back(info->name);
            return names; })
        // 功能元数据：除名字外的展示信息、导航入口与文件入口
        .def("feature_infos", [](Session& s) {
            py::list result;
            for (const systems::feature::FeatureInfo* info : s.featureSystem().getFeatureInfos()) {
                py::dict item;
                item["name"] = info->name;
                item["display_name"] = info->display_name;
                item["description"] = info->description;
                item["interactive"] = info->interactive;
                item["entry_ids"] = info->navigation.entryIds();
                std::vector<std::string> menu_ids;
                for (const auto& entry : info->navigation.entries()) {
                    if (std::find(menu_ids.begin(), menu_ids.end(), entry.menu_id) == menu_ids.end())
                        menu_ids.push_back(entry.menu_id);
                }
                item["menu_ids"] = menu_ids;
                if (info->file_type) {
                    py::dict file_type;
                    file_type["direction"] = fileDirectionName(info->file_type->direction);
                    file_type["extensions"] = info->file_type->extensions;
                    item["file_type"] = file_type;
                } else {
                    item["file_type"] = py::none();
                }
                result.append(item);
            }
            return result; },
             "功能元数据：[{name, display_name, description, interactive, entry_ids, menu_ids, file_type}, ...]；"
             "entry_ids 为导航入口身份，menu_ids 为入口所属菜单（去重），"
             "file_type 为 {direction, extensions}（direction 取 import/export）或 None")
        .def("invoke", [](Session& s, const std::string& unique_name) { return anyToPython(s.featureSystem().invoke(unique_name)); })
        .def("set_parameter", [](Session& s, const std::string& unique_name, std::size_t index, py::handle value) -> bool {
            const systems::feature::FeatureParams* params = s.featureSystem().params(unique_name);
            if (!params || index >= params->count())
                throw py::value_error("功能 \"" + unique_name + "\" 不存在参数下标 " + std::to_string(index));
            return s.featureSystem().setParameter(unique_name, index, pythonToArgObject(params->types()[index], value)); })
        // —— 顺序位置传参（参数含义与顺序经 feature_params 查看）——
        // 参数自省：返回声明序的参数描述（类型/默认值/Combo 选项），脚本据此确定
        // call 的传参顺序与取值
        .def("feature_params", [](Session& s, const std::string& unique_name) {
            const systems::feature::FeatureParams* params = s.featureSystem().params(unique_name);
            if (!params)
                throw py::value_error("功能 \"" + unique_name + "\" 不存在");
            py::list result;
            const std::vector<core::ArgType>& types = params->types();
            for (std::size_t i = 0; i < types.size(); ++i) {
                const core::ArgType& type = types[i];
                py::dict item;
                item["index"] = i;
                item["name"] = type.name;
                item["type"] = argTypeName(type.type);
                item["desc"] = type.desc;
                item["default"] = type.content; // 原始 content（Combo 含选项串）
                item["current"] = argObjectToPython(type, params->value(i));
                if (type.type == ArgTypeEnum::Combo)
                    item["options"] = comboOptions(type);
                result.append(item);
            }
            return result;
        }, py::arg("feature"),
           "参数自省：按声明序返回 [{index, name, type, desc, default, current, options?}, ...]；"
           "default 是声明串原文，current 是类型化当前值（Combo 为选项下标、"
           "Selector 为 {ids, type, component_id}、Path 为 UTF-8 文本；尚未选择或取不到时为 None）")
        // 顺序传参调用：实参按声明序映射到参数（前缀可省略，省略者保留当前值），
        // 完成后 invoke——invoke 是操作边界（undo 自动记录 + 通知 flush）
        .def("call", [](Session& s, const std::string& unique_name, py::args args) {
            const systems::feature::FeatureParams* params = s.featureSystem().params(unique_name);
            if (!params)
                throw py::value_error("功能 \"" + unique_name + "\" 不存在");
            const std::vector<core::ArgType>& types = params->types();
            if (args.size() > types.size())
                throw py::value_error("功能 \"" + unique_name + "\" 至多接受 " + std::to_string(types.size())
                                      + " 个参数（按声明顺序），收到 " + std::to_string(args.size()) + " 个");
            for (std::size_t i = 0; i < args.size(); ++i)
                s.featureSystem().setParameter(unique_name, i, pythonToArgObject(types[i], args[i]));
            return anyToPython(s.featureSystem().invoke(unique_name));
        }, py::arg("feature"),
           "顺序传参调用：call(\"CreateBox\", 0, 0, 0, 5, 5, 5, \"新建 Model\")；"
           "前缀之外的参数保留当前值，参数含义经 feature_params 查看");
}
