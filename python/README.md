# Python 嵌入与绑定

`python/` 提供无 Qt 的 `python::Runtime` 宿主静态库与 `precess` pyd 绑定模块；GUI 侧的 `QPythonRuntime` 只是 QObject/QML 薄壳，无头 CLI 复用同一宿主。

## 构建模式与降级

- `precess_runtime` 目标恒存在；Python3 + pybind11 缺失、`PRECESS_BUILD_PYTHON=OFF` 或 wasm 时自动降级为桩实现——“不可用”是运行时状态（`available` 恒 false），宿主侧不写条件编译。
- precess pyd 与插件同理，须与主程序同编译器、同配置、同依赖版本构建。

## 线程与生命周期

- **线程归属分两层**：`python::Runtime` API、绑定的会话对象与 `precess.app` 定时器表只在宿主（GUI）线程触碰，渲染线程不得触碰 Python；纯 Python 后台线程可以运行（初始化完成后 `idle_gil` 在宿主空闲期释放 GIL，各 Python 入口按作用域获取），前提是不触碰上述对象，且在解释器终结前完全退出。
- 解释器懒初始化（控制台首次使用时启动）。
- 活会话以引用策略注入 `precess.current`（Python 不持有所有权），故宿主析构必须先终结解释器、再析构会话。
- 同时含 Qt 头与 Python/pybind11 头的编译单元，须取消并随后还原 Qt 的 `slots/signals/emit` 宏（否则破坏 CPython `PyType_Spec::slots`）。

## 解释器与路径探测

- 标准库根（`python_home`）由宿主运行期探测：随包分发的可移植标准库 `<exe_dir>/Lib` → 构建期导出的 `PRECESS_PYTHON_HOME_DIR`（存在才用）。
- 安装规则把 pyd 装到 `<exe_dir>/python`、`Lib/`/`DLLs/` 随包分发到 exe 目录；构建树由 `precess_bindings` 构建后把解释器运行库（Windows 的 `python3xx.dll`，经 FindPython 导入目标求值、不硬编码版本）拷至构建根目录——Qt 工程运行时产物统一在此，运行／调试不依赖 PATH（类 Unix 的 libpython 由 rpath 解析，无需拷贝）。
- 解释器选择经可选缓存变量 `PRECESS_PYTHON_PATH`（解释器所在目录，经 `Python3_ROOT_DIR` 转交 FindPython、平台命名差异由模块处理，仅构建期生效，留空用系统 PATH 发现）。
- `sys.path` 注入 precess 扩展模块目录（候选 `<exe_dir>/python` 与构建树输出目录）。

## `precess.app` 子模块

- app/model 的 `QPythonAppModule` 经 pybind11 直接创建 app 专属可 import 子模块 `precess.app`（挂父模块属性 + 登记 `sys.modules`，`precess` 是单 pyd 扩展模块无 `__path__`，导入器发现不了其下子模块）并注册任意签名本机函数（pybind11 全套类型转换器可用；后续 app 侧 Python 函数统一收在该子模块，对模块句柄继续 `def` 即加）。
- pybind11 头仅真实模式可用，真／桩编入恒存在的 `pythonApp` 静态库目标（按 `precess_bindings` 存在性在目标定义处一次判定，同 `precess_runtime` 模式；`QPythonRuntime` 接入层亦编入其中，QML 类型经 modelQml 的 `QPythonRuntimeQml.h` 外来包装注册），消费方（modelQml、测试）直接链接，业务代码无 `#ifdef`。
- 宿主配置宏（`PRECESS_PYTHON_HOME`/`PRECESS_PYTHON_MODULE_DIR`）随 `precess_runtime` PUBLIC 传递。
- 定时策略（QTimer 单发定时器表）、回调唤起与生命周期全由 app 管理（约定 GUI 主线程，回调异常格式化记日志），关停须先于解释器终结（`py::object` 先释放）；裸 precess 绑定不含 app 函数（`precess.app` 由宿主注册，契约由 `test_precess.py` 固定）。
