# 模型数据与写入契约

面向 `model/data/` 的数据结构、模型写路径与写权限。undo／预览／操作边界见 [Undo.md](Undo.md)；具体字段与实现约定以 `MeshData.h`、`ComponentData.h`、`ModelLayer.h`、`ModelScope.h` 注释为准。

## 写路径收口（写必脏 + 操作边界 flush）

- 写模型数据必须经 `ComponentOperator` 语义接口（`appendPoint`/`appendFace`/`replaceMesh`/`materializeEdge` 等）或可写入口 `editableMesh(kind)`。
- **获取可写入口即标脏**：Topology 类立即失效邻接懒表并记入待通知集合（去重），NonTopology 仅记集合不失效懒表。
- **通知由操作边界 `ModelLayer::flushNotifications()` 统一发出，插件不得手调通知**（`ComponentOperator::notifyChanged` 已删除）；`component()`/`mesh()` 只读（返回 const），只读访问不标脏。
- 结构操作（`addGeometryComponent`/`addModel`/`removeModel`/`removeComponent`）保持即时通知，不进待通知集合。

## 操作与通知边界

**操作与通知边界分离**：

- 正式 undo 边界由 `EditSystem::call`、`Session` 删除入口、`FeatureSystem::invoke`（execute）和正式 job 的 GUI 提交段建立。同步子调用共用唯一正式捕获与深度，外层决定标签、owner 与预览处置；不建立子捕获栈。
- 结构写也须有明确边界，取消边界外即时组记录的特例；初始化与退出清理由框架显式使用 `ModelScope::Kind::Cleanup`／`UndoStack::RecordingPause`，不产生历史，仍受线程与占用约束。
- `FeatureEventGateway`、普通 `onKeyEvent` 与生命周期回调只 flush，不创建正式记录；网关暂存器在构造时固定绑定，仅 `ModelEvent` 持延后回放令牌，其他事件同步经 `const&` 投递；事件写必须归本功能预览。
- 注册 `KeyBinding::execute=true` 明确声明一次性快捷命令，由框架路由 `invoke`；默认按键绑定仍为预览／非模型回调。按键在原始 `EventBus` 发布后经 `ModelScope::Notify` 收尾，通知异常记日志、不覆盖路由业务异常。
- 预览 job 回写只更新发布时同身份的层，不开正式记录。
- 通知边界还包括既有 app／QML 入口；新增执行路径须明确属于正式操作、临时预览或只读路径。

## 模型写权限与操作占用

- `ModelLayer::WriteOperation` 是带身份的唯一操作占用，以 `unique_ptr` 独占持有凭证；忙时在创建凭证前拒绝，旧身份不能释放后继操作。底层 `WriteAuthority` 控制块仍共享，保留模型移动与凭证生命周期保证。
- 真实层组件与结构写共用模型写闸，先检查 GUI 线程亲和与当前操作写段授权，再由记录器统一判定记账归属；无归属写在修改数据、gid 与缓存前抛 `ModelOperationBusy` 并带调用点，记录钩子只负责捕获；worker 真实层写始终抛异常，影子层明确豁免线程闸。
- `WritePrivilege` 仅在框架提交／同步计算／退出清理段携有效操作身份授予，功能 owner 不作写权限凭证；`writesPending` 读同一占用，`writesFrozen` 仅派生遮罩类别。
- 通知 flush 暂停写段授权，避免监听者在记账完成后插入写；占用由 `JobRunner` 在 GUI 一次申请与释放，没有操作回调桥；写权状态仅由所属线程维护。`ModelScope` 仅管记账与通知，不授予写权限；`Job` 状态、错误写入、执行闭包与回调由 Runner 私有持有，插件只查询或取消。

## 网格数据与点 id

**网格数据与点 id 约定**（详见 `MeshData.h` / `ComponentData.h` 注释）：

- `MeshData` 自包含（坐标常驻 `vertex_positions_`，连通性数组存组件内局部点索引）。
- 局部点索引只增不改号、不重排（`MeshAdjacency` 持久边身份与快照恢复依赖）。
- `Selection` / `PickInfo` 携带全局点 id（gid），写连通性前经 `ModelLayer::pointIdMap()` 换算。
- 整网格替换经 `ComponentOperator::replaceMesh`（gid 纪律内建），运行期加点经 `ComponentOperator::appendPoint`（原子四连），其余 gid 伴生表受控点经 `ComponentData::ensurePointGlobalIds` 补缺。

## 快照原语

**快照原语约定**：

- 组件级 `ComponentOperator::takeSnapshot/restoreSnapshot`、模型级 `ModelLayer::takeModelSnapshot/restoreModel/restoreComponent` 为快照／恢复统一入口。
- 快照只装源数据与身份数据（派生缓存——邻接边表、几何子形状 type_maps——不进快照、恢复后重建；几何 gid 向量是身份数据随快照保留），恢复含 gid 对账（点／边 gid 经 `MeshIDMap::reclaim`、几何 gid 经 `GeometryRegistry::reclaim*` 均按原值拿回、组件／模型按原 id 插回）。
- `restoreSnapshot` 恢复后标脏（Topology），通知延迟到操作边界 flush 统一发出；undo 后选择集清空（`Selection` 持有的 gid／稳定 id 不作跨 undo 保证，尽管 gid 实际按原值恢复）。
