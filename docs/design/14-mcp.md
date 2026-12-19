# 14 MCP 接入

通过 atribox-cli mcp serve 启动本地子进程，采用 stdio 与 JSON-RPC。标准输出仅含 UTF-8 协议消息，日志写标准错误并脱敏。无需常驻网络端口或脚本运行时。结束输入时收尾并退出，持久化任务由后台持有。

## 工具与资源

根据权限和模块可用性生成工具列表。每个工具带名称、描述、输入输出 Schema、操作属性和同源的 Application 操作名。工具属性供调用方判断，服务端仍须执行实际授权。

| 领域 | 代表性工具 | 资源 |
|---|---|---|
| 游戏库 | game_list、game_search、game_get、game_import、game_update、game_launch、library_scan | 库摘要、作品详情 |
| 元数据与路线 | metadata_search、metadata_match、route_update | 路线与笔记 |
| 存档 | save_detect、save_list、save_backup、save_restore、save_diff | 单个作品的快照和会话 |
| 同步与任务 | sync_status、sync_run、task_get、stats_query、doctor_run | 同步状态、月度统计、系统能力 |

资源使用 atribox:// 命名空间。读取前检查权限及隐私，分页且默认返回摘要。结构化业务错误保留 code 与 retryable，协议错误由适配层处理。兼容客户端可协商 Tasks 扩展，普通客户端始终可按任务 ID 查询。禁止通用 SQL 或 shell 工具。

最小协议验收覆盖初始化、工具发现、只读查询、越权拒绝、资源过滤、管道关闭及标准输出纯净性。
