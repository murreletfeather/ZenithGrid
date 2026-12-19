# 构建、测试与打包（主工程）

本文件记录主工程构建预设、项目内插件与两用示例接入、测试框架和打包工具链细节。源外 SDK 插件工程的构建、安装与加载见 [SDK skill](../sdk/skills/zenithgrid-external-plugin-development/SKILL.md) 及其 [build.md](../sdk/skills/zenithgrid-external-plugin-development/references/build.md)。

## 构建系统与工具链

- 构建系统：CMake 3.27+ 与 Ninja；预设见 `CMakePresets.json`（仓库模板，机器无关）与 `CMakeUserPresets.json`（本机覆盖，不入库，见 `.gitignore`）。预设文件均为标准 JSON（无 `//` 注释），命令行 `cmake --preset` 可直接使用。
- C++ 标准：C++20（`CMAKE_CXX_STANDARD 20`，REQUIRED；`source_location` 写入口诊断、`stop_source` 取消、`char8_t`/`u8string` 迁移等已依赖，不回退）。
- 官方 Windows 打包工具链：MSVC 14.30 x64。构建与执行 SDK 安装、CPack 前加载该版本（`vcvars64.bat -vcvars_ver=14.30`，或 `Enter-VsDevShell` 的 `-arch=x64 -host_arch=x64 -vcvars_ver=14.30`），并核对编译器版本。此项是 SDK 官方打包要求。
- 命令行构建须先加载 MSVC 环境（`vcvars64.bat` 或 VS Developer PowerShell），否则报标准库头文件缺失（C1083 `fstream`/`array`）；Git Bash 中调用 `cmd.exe` 需防路径转换（`MSYS_NO_PATHCONV=1`，`/c` 否则被转为 `C:/`），内联引号易出错时可改写成临时 `.bat` 调用。
- 工具检测用 PowerShell：例如 `Get-Command makensis`（不要用 `where makensis`）。

## 预设与常用命令（Windows，PowerShell）

- 依赖路径：`CMakePresets.json` 的 `base` 预设按环境变量 `PRECESS_DEPS` 定位依赖根（PreCess-deps）；本机具体路径在 `CMakeUserPresets.json` 的 `local-base` 中覆盖（`x64-debug-local` 等预设继承仓库预设并叠加 `local-base`）。
- 配置：`cmake --preset x64-debug`（仓库预设，需先设置 `PRECESS_DEPS`；`x64-release` / `x64-relwithdebinfo` 同理）；本机预设为 `cmake --preset x64-debug-local`。
- 构建：`cmake --build out/build/x64-debug`（对应本机预设为 `out/build/x64-debug-local`）。
- 测试：先以 `-DBUILD_TESTING=ON` 配置（默认 OFF），再 `ctest --test-dir out/build/x64-debug --output-on-failure`。

## 项目内插件与两用示例

- **项目内插件（`plugins/`）**：由主工程子目录注册，直接使用 `precess_add_*_plugin`，继承目标与依赖，无需声明 `project()`、查找 SDK 或调用 `precess_plugin_install`；装配函数自动加入 AllPlugins 并安装。
- **两用示例（`examples/`）**：随主程序构建由 `PRECESS_BUILD_EXAMPLES=ON` 启用；同一 `CMakeLists.txt` 保留 SDK 独立入口，`project()`、SDK 查找及显式安装只在 `if(NOT PRECESS_PLUGIN_IN_TREE)` 下执行。随主程序构建时与项目内动态插件共用 `${CMAKE_BINARY_DIR}/plugins` 和 AllPlugins 安装目录（macOS 共用 bundle 目录）。SDK 独立开发另见 [SDK skill](../sdk/skills/zenithgrid-external-plugin-development/SKILL.md)。

## 测试框架

- 模块单元测试用 **Catch2**：`cmake/PreCessPluginTesting.cmake` 的 `precess_add_test` / `precess_test_link_libraries`，顶层 `include(PreCessPluginTesting)` 引入；测试代码见各模块 `test/` 目录（如 `model/data/test/`、`model/systems/feature/test/`）。
- 新特性必须配套测试用例；修 bug 时尽量补可复现的回归测试。
- 不要向无测试的模块强行塞测试框架；遵循该模块既有测试模式。

## 插件共享头文件与 ABI

- 修改被插件共享的 `core/`、`model/` 头文件（如 `InteractiveTypes.h`、`InteractionState.h`）后必须全量构建（含插件目标）再做手动验证：插件 DLL 运行时动态加载、不是 `PreCess.exe` 的链接依赖，`cmake --build --target PreCess` 不会让插件随之重建；新旧 ABI 混用会产生难以排查的内存错乱（如“测量崩溃”即此原因）。
- Ninja 偶见头文件变更不重编（同类 ABI 混用），构建后行为异常时先 `--target clean` 全量重编再排查。
