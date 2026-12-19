# undo/redo、预览层与操作边界

面向 `UndoStack`、`UndoRecorder`、预览层与功能会话。写入路径、操作与通知边界、写权限见 [README.md](README.md)；头文件签名以 `UndoStack.h`、`ModelScope.h`、`ModelLayer.h` 为准。

## 基本机制

- **混合记录模式**：`model/data/UndoStack` 实现 `UndoRecorder` 钩子挂接 `ModelLayer::setUndoRecorder`；无 Qt 的 `Session` 构造栈并注入 Edit / Feature 系统，QML 经 `QModelManager.undoStack`（`QUndoStackAdaptor`）访问。
- **默认边界自动记录**：操作边界（`beginOperation/commitOperation`，挂点见 [README.md](README.md) 的“操作与通知边界”）内组件**首次标脏**经写前钩子克隆 before-image，commit 补 after-image 成一条记录；空操作丢弃，栈深上限 `kMaxDepth=32` 溢出丢最旧。简单操作零插件代码。

## 预览层

- **插件预览层（savepoint）**：`ctx.undo.beginScope(label)` 开层，`revertScope` 回起点并保持层，`cancelScope` 回滚关闭。插件控制两次 execute 之间的预览更新，层可跨事件存活，不形成快照链或正式历史项。插件面不暴露 `commitScope`/`inOperation` 配对责任。execute 收尾由框架吸收临时捕获、关闭层、补 after-image 并提交正式操作；正常与异常收尾都保留部分效果的可撤销语义。无模型改动则丢弃空记录。
- **预览归属与收尾**：捕获覆盖层内全部组件和结构修改。事件只写自己的层，不借用其他层或外层正式边界；无层写与结构写均在动数据前拒绝，事件不能入栈、清 redo、折叠会话或确认层。唯一预览捕获独立于正式边界栈；相同 owner 的 execute 继续预览捕获，写保留最早 before-image；执行结束后关闭层，含 execute 内新开层及已有非空预览但 execute 无新增写的情况。其他正式入口在解析目标或准备影子快照之前先回滚旧预览；execute 内同步嵌套调用继续外层捕获；只读事件不抢占。预览回写带发布时层身份，迟到结果不能落入重开的层。
- **预览执行路径规则**：层打开时用户 undo=`cancelScope`（回滚关闭，不动历史），redo 空转；任务占用期 undo/redo 仍拒绝。插件开新层丢弃旧层，同 owner execute 使用预览并在收尾确认；其他正式入口抢占时回滚关闭。功能退出残留层由框架取消，忙时先取消任务并延后清理。切换到导出功能同样丢弃未确认的临时预览，导出读取切换后的模型状态。

## 功能会话

**功能会话（activate → deactivate 收尾折叠成一条）**：

- `setFeatureActive` 进入时 `beginSession(功能唯一名, 功能显示名)`、退出时 `endSession`。会话**不是帧**——不占帧栈，因此不锁撤销、模态事件循环规则与层的归属判定都不受影响（会话跨任意多次事件轮次是设计使然）。
- 只给**会话所有者**成的记录（execute / 正式任务回写，经 `OwnerScope` 打上所有者）打会话标，收尾把**栈顶连续**的同标记录折叠成一条（一个功能会话 = 一条撤销条目），夹在中间的旁路记录不折叠——跨过别人的记录合并会把别人的改动卷进同一条前像，撤销时会多撤。
- 会话期内每步仍是独立记录、可逐步撤销；**撤销只走统一入口**（界面/`undo()`），会话期与会话外都撤销栈顶记录并移入 redo，不另设会话撤销分支——**插件面不暴露任何撤销 API**（`UndoContext` 只有临时层控制接口）。

## 模态事件循环禁令

**模态嵌套事件循环禁令**：操作边界（`beginOperation/commitOperation`）打开期间与任务回写提交段执行期间，禁止启动嵌套事件循环（模态对话框、`QEventLoop::exec`、任何本地事件泵）。边界是同步段——一旦跨过事件循环轮次，插队事件就可能落进未收尾的边界，造成记录错乱或回写中断。三道运行时守卫（撤销入口在边界内拒绝、恢复中拒绝重入开记录、异步提交遇未闭合边界时一次拒绝并按 Failed 收尾，不重投）是兜底不是许可：异步提交撞上未闭合边界时优先检查嵌套事件循环；恢复中的观察者同步回调也不得开正式操作。

## 边界联动与结构操作

- **undo 后选择集清空已机制化**：`QUndoStackAdaptor::applied` 信号 → QML 统一 `clearSelection`（`CentralRenderArea`）。
- **结构操作**：正式边界内并入当前操作，预览内归临时捕获并随层回滚或 execute 收尾确认；事件中的结构写也必须有本功能预览，禁止在事件里即时成记录。IO 导入与 Session 删除由框架建立明确边界；有记录器的裸结构写在动数据前拒绝，初始化／退出清理显式抑制记录。
