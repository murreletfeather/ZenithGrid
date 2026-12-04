# ZenithGrid 本机 MCP 接口

先正常启动 ZenithGrid 桌面程序，再用支持 Streamable HTTP 的 MCP 客户端连接同一台电脑上的 `http://127.0.0.1:8765/mcp`。在应用的「视图 → 复制 MCP 连接信息」中获取 URL 和 `Authorization: Bearer …` 请求头。默认凭据每次启动重新生成。若要使用固定凭据，在启动应用前设置 `ZENITHGRID_MCP_TOKEN`。端口可通过 `ZENITHGRID_MCP_PORT` 配置，设为 `0` 时由系统分配，实际端口以复制的地址为准。

服务提供 MCP `2025-11-25` Streamable HTTP，使用 JSON 响应。客户端先执行 `initialize`，随后发送 `notifications/initialized`，即可用 `tools/list` 发现工具。

| 工具 | 参数 | 结果 |
| --- | --- | --- |
| `list_models` | 空对象 | 当前窗口的模型和组件摘要，含 ID、名称及数据类型 |
| `create_box` | `length_x`、`length_y`、`length_z` 为正数，`origin_x`、`origin_y`、`origin_z` 默认为 0 | 在当前会话新建模型承载长方体，返回模型和组件 ID。可在窗口中撤销与重做。空白会话首次创建时自动适配视图 |

HTTP 传输使用 [cpp-httplib v0.68.0](https://github.com/yhirose/cpp-httplib/tree/197d1247bd7baabf49ebe6b8813a3a3266ecab23)，原始头文件与 MIT 许可保存在 [third_party/cpp-httplib](third_party/cpp-httplib/)。
