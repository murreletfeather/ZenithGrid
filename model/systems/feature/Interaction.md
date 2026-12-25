# 视口交互与线程约定

面向声明 `interactive` 的功能及宿主、渲染适配层。状态字段与实现细节以 `model/systems/core/InteractionState.h` 注释为准，功能侧订阅接口见 `InteractionContext.h`。

## 交互线程约定

改动前先读 `InteractionState.h` 注释：

- 交互回调（`onPick`/`onHover`）由**渲染线程**调用，`annotations` 为拉取契约（功能在回调中直写、渲染层拉取绘制）。
- **GUI 线程不得直接修改交互状态与标注**，变更经 `requestRefresh()`（纯刷新通知，重复置位自动合并）或 `deferRefresh(op)`（操作延迟到渲染线程执行后再刷新）通知，渲染线程 `InteractionService::syncPending()` 统一消费。
- `setActive` 启停均自动 notify，单激活约定由 `FeatureSystem` 装配。
- 会话边界的现场清理走 feature 级 `deactivate()` + `deferRefresh`：框架定序保证 `deactivate()` 先于交互下线（`setActive(false)`），下线迁移（`syncState`）先消费 `deferred_op` 再 `clearSession`，清理必执行并触发重绘。

## 同步前提

- **GUI、渲染与 worker 的同步前提**：`QQuickVTKItem::initializeVTK`、`destroyingVTK` 和 `dispatch_async` 回调在渲染线程执行时，GUI 线程被阻塞；这一同步不包含独立的 worker。
- `JobRunner` 的模型操作占用约束模型写入与管理操作，不会暂停渲染线程；任务与占用规则见 [job/README.md](../job/README.md)。
