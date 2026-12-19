# AGENTS.md — ZenithGrid 臻格 AI 协作开发提示词

> 本文件是面向 AI 编程助手（Codex / Copilot / Cursor 等）与人类贡献者的统一开发规范。
> 作用范围为整个仓库。提交代码前请遵循本文件，并参考 Wiki《代码提交规范》《项目文件结构》《项目贡献者指南》。
> 规则按重要程度从上到下排列：越靠前越不能违反。当有冲突时，在不确定的情况下请先询问人类贡献者。
> 当用户违反本规范、用户给出有助于项目开发的知识或是随开发过程中AGENTS.md逐渐陈旧时，AI 助手应提示用户并建议修改或补充 AGENTS.md。

---

## 0. 给 AI 助手的元指令（最高优先级）

- **先理解，再动手**：修改前先阅读相关目录的代码与依赖关系（见第 2 节），不要凭猜测改动。
- **最小化改动（默认）**：只做与当前任务直接相关的修改，保持与现有代码风格一致；不顺手重命名、不重排无关文件、不“顺便”修无关 bug（可在结论里提示）。
- **适时提出重构建议**：最小化改动不等于回避结构性问题。任务中发现现有代码存在结构性缺陷（模式误用、职责错位、重复实现、隐患级联修补等）时，先完成最小修复，同时在结论中向用户说明根因、给出重构方案与影响范围；经用户明确同意后实施的重构不受最小化改动限制，未获同意不得擅自扩大改动范围。评估优先级时以**是否引入新的复杂性维度**为重要判据：现有实现或拟议改动会引入新的复杂性维度（新概念、新状态、新依赖方向）的，优先考虑重构；不引入新维度的"整齐化"重构可暂缓。
- **根因优先**：从根本原因修复，避免表层补丁。
- **不臆造**：不确定的 API、路径、依赖必须先在仓库中检索确认；找不到就说明，不要编造。
- **尊重许可证边界**：本仓库自有代码统一采用 **LGPLv3**，第三方组件遵循各自许可证。不得引入会要求本仓库本体按 GPL / AGPL 分发的代码或依赖；引入第三方组件前须核对许可并保留原声明（见第 7 节）。
- **默认不新建 worktree**：默认在用户指定的现有工作区完成修改、构建和测试，不自动创建或切换到 Git worktree；只有用户明确要求时才新建 worktree。隔离提交时优先筛选文件或差异，不以此为由自动新建 worktree。
- **不擅自提交**：除非用户明确要求，不执行 `git commit` / `git push` / 建分支。
- **沟通语言**：与中文贡献者沟通、注释、commit message 默认使用中文（术语保留英文）。
- **改完即说明**：交付时简述改了什么、为什么、影响哪些模块、如何验证。
- **做前提示建议，做后提醒裁决**：遇到语义/接口约定或未决事项，动手前先提示用户并给出对比、建议与原因，由用户裁定后再固化。完成工作后，向用户提醒过程中发现的、可能需要额外裁决的遗留事项（暂缓改进、契约歧义、隐患等）。

---

## 1. 项目概览

- **定位**：专注网格处理的 CAE 前处理软件，面向网格算法开发者与工业界需求。
- **架构**：**插件化架构**，功能封装在插件中，主程序运行时按需加载。
- **技术栈**：C++20、CMake、Qt Quick 6（QML）、VTK、OpenCASCADE、spdlog、Catch2。
- **目标平台**：跨平台（Windows / Linux / macOS），当前主力为 Windows + MSVC。
- **错误处理机制**：使用 **异常**（不要用错误码裸返回风格替代）。
- **迭代计划**：`README.md` 的「🗺️路线图」节是迭代计划与进度的记录，**只记计划与进行中的事项**：路线图已有条目可勾选进度或为进行中任务拆分小点；除非是计划中的大型特性，**不要为已完成的新特性向路线图新增条目**，避免路线图沦为变更日志。新完成的功能特性可考虑改以**功能特性描述**的形式补充到 README 的功能介绍处。
- **版本与接口稳定性**：项目处于**预览阶段**（0.x），接口随时可能发生二进制级/源代码级的不兼容变更，不提供稳定性承诺；项目内插件及随主程序构建的示例使用同一构建环境；SDK 独立插件须与目标主程序保持 ABI 兼容（构建与验证见第 8 节）。

---

## 2. 目录结构与依赖关系（改代码前必读）

依赖只能单向，**不要制造反向或循环依赖**：

- `core/`：项目通用基础类型，所有层都可依赖（含 `EventBus` 事件总线）。
- `model/`：业务逻辑层，依赖 `core`。
  - `model/data/`：底层数据结构（`ModelData`、`MeshData`、`ModelLayer` 等）。
  - `model/ops/`：基于数据结构的操作，依赖 `model/data`。
  - `model/systems/`：系统层（功能系统、旧编辑系统），负责插件注册与按字符串分发调用，依赖 `model/data`、`core`。
    - `model/systems/feature/`：功能系统 `FeatureSystem`，事件驱动的功能注册与调用：功能可注册参数/菜单/按键绑定，经 `EventBus` 订阅按键、参数变更、模型事件，通过 `FeatureContext` 访问模型层；声明 `interactive` 的功能另经 `InteractionContext` 订阅渲染线程驱动的视口交互（见 `model/systems/feature/Interaction.md`）。
  - `model/session/`：会话层，无 Qt 的组合根 `Session`（装配模型层 / undo 栈 / `EventBus` / 插件系统并有序拆解，内部转发观察者把模型通知桥接为 `ModelEvent`）与原生查询 `SessionQuery`（返回类型化结构体），供 QML 适配层与脚本宿主共用，依赖 `model/data`、`model/ops`、`model/systems`、`core`。
- `app/`：程序与界面实现，依赖 `model`、`core`。
  - `app/core/` → `core`
  - `app/model/` → `model`、`core`、`app/core`（model 的 Qt 接口、数据绑定；可选内嵌 Python 运行时 `QPythonRuntime`，见 `python/README.md`）
  - `app/render/` → `app/model`（VTK 渲染窗口控件）
  - `app/dock/`：内嵌停靠组件（`tree/` 布局树、`docking/` 停靠语义与拖放、`ui/` QtQuick 视图与 QML），对外仅暴露 `Docking.h` 的 `dock::init(QQmlEngine*)` 与 `PreCess.Docking` QML 模块（类型 `DockHost`/`DockPanel`，枚举经 `Tokens`）；只被 `app` 使用，禁止被 `core/`、`model/`、`plugins/` 依赖；**日志例外**：该目录刻意仅依赖 Qt（Core/Gui/Quick），不引入 spdlog，QML 加载类告警沿用 `qWarning`（其余 C++ 模块仍按 spdlog 规范）
  - `app/*.qml` → `app/model`、`app/render`、`app/core`（界面布局与更新，仅做轻量数据处理，不承载主业务逻辑）
- `plugins/`：项目内产品插件，依赖 `model/systems`、`model/data`、`core`，随主工程构建，不依赖 `app`。
  - 功能插件位于 `plugins/feature/`，文件插件位于其下的 `file/`。`plugins/edit/` 只维护现有旧插件。
- `examples/`：同时支持随主程序构建和 SDK 独立构建的示例，源码及测试随 SDK 分发；主工程通过 `PRECESS_BUILD_EXAMPLES` 决定是否构建。
- `python/`：precess Python 绑定模块（pyd）与内嵌解释器宿主 `python::Runtime`（LGPLv3，无 Qt；依赖 `model/session`）。

**依赖速记**：`app → model → core`；`plugins → model + core`；QML 只调依赖包功能、不写主业务逻辑。

**新增业务功能统一走 Feature**：新增算法、编辑、文件导入导出与通用业务功能使用 `FeatureHandler` / `FeatureSystem`，在 setup 声明参数、菜单或分类导航，经 `FeatureContext` 执行。`EditHandler` / `EditSystem` 及其插件构建入口已废弃并冻结，仅保留既有插件和脚本调用；不新增旧插件、不扩展旧接口、不借常规清理重构旧实现。仅为既有缺陷修复或后续明确安排的迁移、删除修改旧路径，并保留回归验证。维护范围与后续移除条件见 `model/systems/edit/README.md`。

---

## 3. 命名规范

- **C++ 类 / 结构体 / 枚举**：大驼峰 `MyClass`、`ModelActor`；继承 `QObject` 的类以大写 `Q` 开头。
- **QML 控件名 / 文件名**：大驼峰。
- **C++ 函数 / QML 成员函数**：小驼峰，优先 `动词+领域名词`（`doSomething`、`changeRenderMode`）；bool 返回值用 `isSomething` / `trySomething`；必要时追加 `forXxx` / `withXxx` / `byXxx`。若无法用“动词+名词”概括，按单一职责拆分函数。
- **C++ 信号**：小驼峰 `on+变量+Change` 或 `on+动词+名词`（`onNameChange`、`onSendData`）；**QML 信号**同样小驼峰但去掉开头 `on`。
- **C++ 局部变量**：下划线 `model_name`、`block_id`；容器用复数 `block_ids`。
- **C++ 类成员变量（非结构体）**：下划线 + 尾下划线 `data_`、`patch_ids_`。

---

## 4. 代码格式与文件编码

- **编码**：统一 **UTF-8 无签名（无 BOM）**；**行尾 CRLF**。
- **C++ 格式**：遵循根目录 `.clang-format`（BasedOnStyle: WebKit，缩进 4 空格）。VS 中 `Ctrl+K, Ctrl+D` 格式化。
- **QML 格式**：遵循 `.qmlformat.ini`（缩进 4，行尾 native）。
- 不要手动重排已格式化文件；提交前确保通过 clang-format / qmlformat。

---

## 5. 头文件与 C++ 编码细则

- **前向声明优先**：能用前向声明就用，减少 include、隔离依赖、加速并行编译。
  - 头文件中类成员/参数为 `A*`、`A&`、`shared_ptr<A>`、`weak_ptr<A>`、`vector<A*>` 等**只持有指针/引用**时，用前向声明；在对应 `.cpp` 中再 include 完整头文件。
  - **必须 include**（不可前向声明）的情况：A 是标准库类型；A 以**值类型**作成员/参数或 `vector<A>` 等需要知道大小的容器；使用 `unique_ptr<A>` 时（需在 cpp 中分离析构）。
- **覆盖虚函数**必须写 `override`。
- **include 顺序**：从小到大、从少用到多用，按需 include。
- **include 写法**：标准库与三方库用 `<>`，本项目头文件一律用 `""`。
- **头文件路径**：禁止相对路径找头文件；找不到说明 CMake 库依赖未配好，去修 CMake。
- **new 限制**：仅在使用 Qt 框架对象、OCC 智能指针时才允许 `new` 显式初始化；其余优先栈对象 / 标准库智能指针。
- 注意 `const&` 作函数参数的生命周期陷阱。
- 参考：CppCoreGuidelines、华为 C/C++ 编程规范。

---

## 6. 注释规范（Doxygen）

- 原则：简洁的行内注释 + 必要的详细说明；注释解释“为什么”，不要复述代码。记录已裁定约定、调用约束和实现原因；不写设计讨论/未决考虑、修改史
- **TODO 只记录用户已定暂缓的事项**：TODO 表示经用户裁决过方向已确定、本次不做的后续工作。写明目标状态或触发条件；放在最贴近将来改动的位置，同一事项只写一处，其他位置交叉引用；完成后删除或更新。
- **文件头注释**（尤其声明全局符号的头文件）用 Doxygen 块注释：`@file`、`@brief`（可空行后接详细描述）、可选 `@author`、`@date`。
- **符号注释**（类/函数/变量/属性/信号）置于声明前：函数用 `@brief`、`@tparam`、`@param`、`@return`。
- **逻辑注释**：循环/分支前说明作用与条件；长代码用空行分段，每段首行注释说明该段作用（逻辑注释不要求 Doxygen 格式）。
- 现有代码常见风格：`/** ... */` 块注释、`//! @brief`、行尾 `//> ...`，新代码与所在文件保持一致。
- 注释会经 Doxygen 生成 API 文档（见 `Doxyfile`），保持可生成。

---

## 7. 许可证边界（务必小心）

**本仓库自有代码统一采用 LGPLv3，第三方组件遵循各自许可证。**

- **自有代码与材料**：`core/`、`model/`、`app/`、`plugins/`、`python/`、`examples/`、`sdk/`、`cmake/`、`resource/`、测试、文档及根目录构建与配置文件统一采用 LGPLv3（`LGPL-3.0-only`）。
- **第三方组件**：源码、库与资源保留原版权声明和许可证，不因所在目录或本仓库许可变更而重新许可；新增组件须核对实际版本条款。
- **分发义务**：遵守 LGPLv3 的源码提供、声明保留及适用的库替换 / 重新链接要求。允许合规闭源链接，不代表可以闭源分发对 LGPL 本体的修改。
- **外部插件**：ZenithGridAddons 等独立工程保留其自身许可证；分仓不自动豁免组合分发时的 GPL / AGPL 义务。
- **新增贡献与依赖**：自有贡献须有权按 LGPLv3 许可；第三方代码保留原声明。不得引入会要求本仓库本体按 GPL / AGPL 分发的代码或依赖。
- **依赖方向**：第 2 节的单向依赖规则继续适用；统一许可证不允许 `core/` / `model/` 反向依赖 `app/` / `plugins/`。
- **正式许可文件**：以 `LICENSE.md`、`LGPLv3-LICENSE.txt` 及其引用的 `GPLv3-LICENSE.txt` 为准；`LICENSE.zh-CN.md` 仅作中文参考。

---

## 8. 构建、测试与验证

- **构建系统**：CMake 3.27+ 与 Ninja，预设见 `CMakePresets.json`（仓库模板，机器无关）与 `CMakeUserPresets.json`（本机覆盖，不入库，见 `.gitignore`）。
- **C++ 标准**：C++20（`CMAKE_CXX_STANDARD 20`，REQUIRED；source_location 写入口诊断、stop_source 取消、char8_t/u8string 迁移等已依赖，不回退）。
- **官方 Windows 打包工具链**：MSVC 14.30 x64。构建与执行 SDK 安装、CPack 前加载该版本（`vcvars64.bat -vcvars_ver=14.30`，或 `Enter-VsDevShell` 的 `-arch=x64 -host_arch=x64 -vcvars_ver=14.30`），并核对编译器版本。此项是 SDK 官方打包要求。
- **项目内插件（plugins/）**：由主工程子目录注册，直接使用 `precess_add_*_plugin`，继承目标与依赖，无需声明 `project()`、查找 SDK 或调用 `precess_plugin_install`；装配函数自动加入 AllPlugins 并安装。
- **两用示例（examples/）**：随主程序构建由 `PRECESS_BUILD_EXAMPLES=ON` 启用；同一 CMakeLists 保留 SDK 独立入口，`project()`、SDK 查找及显式安装只在 `if(NOT PRECESS_PLUGIN_IN_TREE)` 下执行。随主程序构建时与项目内动态插件共用 `${CMAKE_BINARY_DIR}/plugins` 和 AllPlugins 安装目录（macOS 共用 bundle 目录）。SDK 独立开发另见 `sdk/skills/zenithgrid-external-plugin-development/SKILL.md`。
- **常用命令（Windows，PowerShell）**：
  - 依赖路径：`CMakePresets.json` 的 `base` 预设按环境变量 `PRECESS_DEPS` 定位依赖根（PreCess-deps）；本机具体路径在 `CMakeUserPresets.json` 的 `local-base` 中覆盖（`x64-debug-local` 等预设继承仓库预设并叠加 `local-base`）。
  - 配置：`cmake --preset x64-debug`（仓库预设，需先设置 `PRECESS_DEPS`；`x64-release` / `x64-relwithdebinfo` 同理）；本机预设为 `cmake --preset x64-debug-local`
  - 构建：`cmake --build out/build/x64-debug`（对应本机预设为 `out/build/x64-debug-local`）
  - 测试：先以 `-DBUILD_TESTING=ON` 配置（默认 OFF），再 `ctest --test-dir out/build/x64-debug --output-on-failure`
  - 注意：预设文件均为标准 JSON（无 `//` 注释），命令行 `cmake --preset` 可直接使用。
  - 注意：命令行构建须先加载 MSVC 环境（`vcvars64.bat` 或 VS Developer PowerShell），否则报标准库头文件缺失（C1083 `fstream`/`array`）；Git Bash 中调用 `cmd.exe` 需防路径转换（`MSYS_NO_PATHCONV=1`，`/c` 否则被转为 `C:/`），内联引号易出错时可改写成临时 `.bat` 调用。
- 测试框架：模块单元测试用 **Catch2**（`cmake/PreCessPluginTesting.cmake` 的 `precess_add_test` / `precess_test_link_libraries`，顶层 `include(PreCessPluginTesting)` 引入），测试代码见各模块 `test/` 目录（如 `model/data/test/`、`model/systems/feature/test/`）。
- **新特性必须配套测试用例**；修 bug 时尽量补可复现的回归测试。
- 不要向无测试的模块强行塞测试框架；遵循该模块既有测试模式。
- 工具检测用 PowerShell：例如 `Get-Command makensis`（不要用 `where makensis`）。
- **插件共享头文件需全量构建**：修改被插件共享的 `core/`、`model/` 头文件（如 `InteractionState.h`、`InteractiveTypes.h`）后必须全量构建（含插件目标）再做手动验证：插件 DLL 运行时动态加载、不是 `PreCess.exe` 的链接依赖，`cmake --build --target PreCess` 不会让插件随之重建；新旧 ABI 混用会产生难以排查的内存错乱（如"测量崩溃"即此原因）。ninja 偶见头文件变更不重编（同类 ABI 混用），构建后行为异常时先 `--target clean` 全量重编再排查。

---

## 9. Git 提交规范

- **Commit 主题**第一行：`类型: 简述`，类型取 `fix/feat/refactor/docs/style/test/chore/perf/ci/build/revert` 之一。
- 空行后正文用 Markdown 详述动机与细节，多用具体类名/包名/术语。
- **一个 commit 只做一件事**；既改 A 又改 B 时拆分提交。
- 分支命名：`feature/AmazingFeature`（功能）等；通过 Fork + Pull Request 合并到主仓库。
- **PR 验收标准**：符合编码与命名规范、文件编码 UTF-8 无 BOM、完成关联 Issue 主要任务、通过现有测试、新特性带测试、能构建且主要功能可用。

---

## 10. 核心约束与阅读路由

跨模块硬约束（细则见各模块文档）：

- **写模型经受控写面**：必须经 `ComponentOperator` 语义接口或 `editableMesh(kind)`；获取可写入口即标脏，通知由操作边界 `ModelLayer::flushNotifications()` 统一发出，插件不得手调通知。写权限与占用见 `model/data/README.md`。
- **目标组件不依赖对象树选中态**：优先由 `Selector` 参数让用户显式选择；对象树／`activeComponent` 只作提示；`Selection::component_id` 是先验信息，不构成硬约定（见 `core/Selection.h`）。
- **界面与功能解耦三原则**：静态能力走声明链，动态状态走事件回调，环境状态走上下文访问；通用界面禁止按插件名／功能名特判。
- **写模型线程归属**：后台任务在唯一工作线程串行执行，准备／提交／清理／终态通知在宿主线程；插件不得自建线程写模型。

阅读路由（改到对应区域前先读）：

| 改动区域 | 先读 |
| --- | --- |
| Feature 插件、参数、导航、上下文、事件网关、界面解耦 | `model/systems/feature/README.md`（导航另见 `Navigation.md`） |
| 视口交互、标注、交互线程 | `model/systems/feature/Interaction.md` + `model/systems/core/InteractionState.h` |
| 任务、`JobRunner`、影子组件、取消、退出与忙时 | `model/systems/job/README.md` + `model/systems/job/JobRunner.h` |
| 模型写入、通知边界、写权限、网格数据、快照 | `model/data/README.md` |
| undo/redo、预览层、功能会话、操作边界、结构操作 | `model/data/Undo.md` |
| Python 嵌入、绑定、运行器与部署 | `python/README.md` |

源外插件（SDK 独立构建）的 API 用法、构建与加载见 [SDK skill](sdk/skills/zenithgrid-external-plugin-development/SKILL.md)；仓库内契约以本表与对应头文件为准。

---

## 11. 提交前自检清单（AI 与人类通用）

- [ ] 改动范围最小、与任务直接相关，未引入无关变更。
- [ ] 命名、注释、格式符合第 3–6 节。
- [ ] 文件 UTF-8 无 BOM、CRLF 行尾。
- [ ] 依赖方向正确，无循环/反向依赖；自有贡献遵循 LGPLv3，第三方声明完整，新增依赖不改变本体的 LGPLv3 许可模式。
- [ ] 头文件按需前向声明 / include，无相对路径 include。
- [ ] 通用界面无插件名 / 功能名特判；插件静态能力、动态状态、环境状态分别经声明链、事件回调、上下文访问（`model/systems/feature/README.md` 界面解耦）。
- [ ] 视口交互状态仅由渲染线程修改；GUI 线程变更经 `requestRefresh` / `deferRefresh` 通知（`model/systems/feature/Interaction.md`）。
- [ ] 能通过构建；涉及逻辑改动已（或建议）跑测试，新特性带测试。
- [ ] 路线图同步合规：仅为路线图中已有（计划/进行中）条目勾选进度或拆分小点；未为已完成的新特性新增路线图条目（新功能按需补充功能特性描述，见第 1 节）。
- [ ] Commit 类型正确、单一职责、信息清晰。
