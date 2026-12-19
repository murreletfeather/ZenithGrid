# ZenithGrid 的 Python MCP 服务

桌面应用使用内嵌 Python 自动启动本机 Streamable HTTP 服务。请求在 GUI 线程调用现有的 `precess.current`。工具目前支持列出模型与组件和创建可撤销的长方体。

## 代码结构

- `zenithgrid_mcp/lifecycle.py` 负责启动、关停和查询连接信息。
- `zenithgrid_mcp/transport.py` 负责本机 HTTP 监听和鉴权。
- `zenithgrid_mcp/host/` 提供 GUI 请求队列、活动会话和宿主回调。
- `zenithgrid_mcp/tools/` 按业务领域维护工具。新增工具时在对应模块声明 `@mcp.tool()`，通过 `server.py` 显式注册，并经 GUI 队列访问会话。

## 部署依赖

使用与桌面构建相同版本和架构的 Python，把依赖安装到构建目录的 `python/zenithgrid_mcp_deps`。例如在仓库根目录执行以下命令，再构建桌面应用。

```powershell
.venv/Scripts/python.exe -m pip install --only-binary=:all: -r app/mcp/requirements.txt --target out/build/x64-debug-local/python/zenithgrid_mcp_deps
```

安装规则会随应用分发脚本和已部署的依赖，包括依赖各自的许可证。未部署依赖或构建没有启用内嵌 Python 时，桌面应用仍可启动。

## 连接

先启动 ZenithGrid，再启动 MCP 客户端。默认地址为 `http://127.0.0.1:8765/mcp`，仅监听回环地址。打开「视图 → Python 控制台」，执行以下命令查看当前 URL 和 `Authorization` 请求头。

```python
import zenithgrid_mcp; print(zenithgrid_mcp.connection_info())
```

默认凭据每次启动重新生成。如需固定配置，在启动 ZenithGrid 前设置 `ZENITHGRID_MCP_TOKEN`。通过 `ZENITHGRID_MCP_PORT` 可设置端口，`0` 由系统自动选择实际端口。连接时保留 `Bearer ` 前缀。

| 工具 | 参数 | 结果 |
| --- | --- | --- |
| `list_components` | `model_id` | 组件、材料 ID、几何及网格存在状态 |
| `inspect_component` | `component_id` | 几何与网格各自的点、边、面、体数量（缺失时为 null），以及网格属性摘要 |
| `undo` / `redo` | 空对象 | 操作当前窗口共享历史，返回 success、status、label。模型忙时返回工具错误 |
| `list_models` | 空对象 | 当前窗口中的模型和组件摘要 |
| `create_box` | 有限正数 `length_x`、`length_y`、`length_z`，可选原点 `origin_x`、`origin_y`、`origin_z` 默认为 0 | 创建一个新模型承载长方体，返回模型与组件 ID |
