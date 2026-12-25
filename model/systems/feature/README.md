# 功能系统（FeatureSystem）

本文件记录仓库内功能插件与宿主侧契约。头文件签名以 `FeatureHandler.h`、`FeatureContext.h`、`FeatureRegistrar.h`、`FeatureNavigation.h` 为准；源外 SDK 插件的 API 用法与示例见 [SDK references](../../../sdk/skills/zenithgrid-external-plugin-development/references/development.md)，不在这里重复。导航规则见 [Navigation.md](Navigation.md)，视口交互线程见 [Interaction.md](Interaction.md)，任务与忙时规则见 [job/README.md](../job/README.md)，模型写入见 [data/README.md](../../data/README.md)。

## 接入与生命周期

- 功能 `Handler` 封装进插件 `PluginHandler`，由 `SystemPluginManager` 注册到对应系统。
- 功能插件（`plugins/feature/`，JSON 的 `system` 字段为 `FeatureSystem`）实现 `FeatureHandler` 接口：注册时 `setup(FeatureRegistrar&, FeatureContext&)` 一次（声明参数/菜单/按键绑定 + 经 `ctx.events` 订阅事件 `KeyEvent`、`ParameterChangedEvent`、`ModelEvent`），注销时 `teardown()` 一次；功能随活动操作切换被反复进入 `activate(FeatureContext&)` / 退出 `deactivate()`（GUI 线程，所有功能可感知，由 `FeatureSystem::setFeatureActive` 驱动）；菜单触发 `execute()`。
- 功能可修改的范围限模型层对象（经 `FeatureContext` 的 `ModelLayer` / `ComponentOperator`）与自身视口交互状态（经 `ctx.interaction`）。示例见 `examples/FeatureDemoPlugin/`，交互功能示例见 `plugins/feature/MeasurePlugin/`，插件层预览范式（`ctx.undo` 层接口）示例见 `examples/ScalePreviewPlugin/`。
- 每个插件目录含 `*.json` 描述文件（见 `plugins/*/.../*.json`）与 `CMakeLists.txt`；新增插件参照同目录既有示例结构。项目内插件由主工程子目录注册，直接使用 `precess_add_*_plugin` 继承目标与依赖，无需声明 `project()`、查找 SDK 或调用 `precess_plugin_install`。
- **文件插件**：每种格式的导入与导出分别实现为 Feature，共享编解码器。在 `setup` 用 `registrar.setFileType` 声明方向与扩展名；导入用 `runWritebackJob`，导出用只读的 `runJob`。
- **SDK 示例与开发引导**：`examples/` 中的 ExternalPlugin、FeatureDemoPlugin、TaskDemoPlugin、ScalePreviewPlugin 只默认分发源码及测试，随 Development 组件安装；框架开发可用 `PRECESS_BUILD_EXAMPLES=ON` 构建。`sdk/skills/zenithgrid-external-plugin-development/` 随 SDK 安装为 `skills/zenithgrid-external-plugin-development/`，独立插件开发先读取该 skill 和任务相关 references。

## 目标组件与选择

- **目标组件不依赖对象树选中态**：按组件执行的操作，框架允许时不要强制要求用户在执行功能前于对象树中选中 component，插件不得依赖该行为；对象树传入的组件身份一律不优先依赖、只视作一种提示，目标组件应优先由参数中的选择器让用户自行选择并解析（`Selection` 的全局点 id 经 `ModelLayer::pointIdMap()` 反查所属组件，面/边类局部 id 选择携带 `component_id`；`component_id` 先验信息语义见 `core/Selection.h`）。各系统落点：
  - 旧编辑系统兼容实现：`EditHandler::execute` 接收 `ModelLayer&` 与 `fallback_component_id`（对象树当前组件，仅提示、可为 -1）；目标组件由选择器参数解析，fallback 仅在选择未携带组件身份时兜底；示例见 `plugins/edit/CreateFacePlugin/`、`plugins/edit/DeleteFacePlugin/`，维护范围见 [edit/README.md](../edit/README.md)。
  - 功能系统：`FeatureContext::activeModel` / `activeComponent` 是对象树选中态的动态查询，只作提示；优先注册 `Selector` 类型参数（`FeatureParams`）让用户显式选择目标。

## 上下文固定服务

- `FeatureContext` 与 `UndoContext` 构造时绑定所属系统和功能身份；查询、任务发布与预览控制均为始终可调用的成员方法，插件不判断接口是否装配。查询结果可空，任务未被接受时返回空，无 undo 栈时预览控制空转。宿主动态 provider 仍由 `FeatureSystem` 持有，晚装配生效。
- `FeatureEntry` 在容器节点内直接持有固定服务并就地构造，条目不可复制／移动；容器扩容不改变上下文、参数、信息与交互状态的地址。
- `InteractionContext` 同样在构造时固定绑定 FeatureSystem 与本条目的 `InteractionState`；单激活按状态身份判定，宿主刷新回调仅由系统持有并支持晚装配与替换，不逐功能注入固定转发闭包。

## 参数与事件

- 订阅 `ctx.events.subscribe<ParameterChangedEvent>` **由网关自动按所属功能过滤**，插件只处理参数下标与业务条件。全局参数观察使用已有 `EventBus`（应用层 `Session::events()`，功能层显式 `ctx.events.bus().subscribe`）；直接总线订阅不经过功能预览网关。
- `Button` 类型参数为无值触发器：计数器载荷，功能约定忽略值、只读参数下标；点击经 `ParameterChangedEvent` 回到功能（GUI 线程）。

## 统一功能入口

- `setup` 用 `registrar.addNavigationMenu/addNavigationGroup` 声明父节点，`registrar.navigation().addEntry` 引用稳定 ID；相同入口自动聚合，同一功能的多个入口共享参数和状态。
- 宿主先注册布局；父节点首次成功定义保留至会话结束，失败不留声明，卸载后空菜单和分组隐藏。
- 插件声明默认顺序，宿主控制排序覆盖；接口与排序规则见 [Navigation.md](Navigation.md)。单个子功能显示参数，多个显示选择器，空入口禁用执行，无入口时归入“功能”菜单。
- 执行使用 `ctx.params` 和 `FeatureContext`；公共头变更后全量重建主程序及全部插件 DLL，保持 ABI 一致。

## 界面解耦

通用界面（`SideBar`、菜单、渲染窗口等）禁止按插件名／功能名特判。

- **静态能力走声明链**：视口交互能力（`interactive`）等一律经 json → `HandlerMetaData` → `FeatureInfo` → `QFeatureInfo` → QML 按声明渲染；新增交互功能不得改动通用界面代码。
- **动态状态走事件回调**：交互结果、进度等经事件／信号传递（如功能回写参数经 `ParameterChangedEvent` → `paramValueChanged` 信号同步 QML 显示），界面不轮询插件内部状态。
- **环境状态走上下文访问**：活动模型／组件、选择集经 `FeatureContext` 固定查询方法与 `App.selection` 获取，功能不反向依赖 app 层。
- 启停类逻辑做成幂等的状态应用（以目标状态为守卫，重复触发无副作用），避免多触发源的命令式调用堆积。
