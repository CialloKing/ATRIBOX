# 02 核心与进程

```mermaid
flowchart TB
  GUI[Qt Widgets] --> API[Application API]
  CLI[CLI] --> API
  MCP[MCP stdio] --> API
  API --> Router{本机写入协调}
  Router -->|短操作且无守护进程| Core[核心业务]
  Router -->|后台托管| IPC[本地 IPC]
  IPC --> Worker[用户态后台任务]
  Worker --> Core
  Core --> DB[SQLite]
  Core --> Platform[进程 文件 凭据]
  Core --> Adapter[数据源与存储适配器]
```

应用入口完成身份、权限、参数与修订检查，调用业务服务并返回 Result。错误含固定 code、可读 message、context 和 retryable。异常在外部模块边界转换。核心用标准库，Qt 类型只出现在桌面适配层。按业务拆分内部库，按具体需求增加接口，不引入运行时插件框架。

## 所有权

- 核心维护作品、版本、安装关系和操作语义。数据库负责事务、建表与[实际结构检查](03-database.md#开发期数据库)，文件恢复另有持久化日志。
- 桌面、CLI、后台分别以 AtriBox、atribox-cli、atriboxd 交付。MCP 是 CLI 子命令。后台按用户与档案单实例运行，Windows 使用 Named Pipe，Linux 使用 Unix Domain Socket。限制访问身份，握手核对协议版本与档案。
- 存在后台时由其协调写入。无后台时短操作在本进程内执行，SQLite 序列化数据库修改。后台接管与直接写入使用同一档案锁协议，跨文件任务还需按存档范围独占。冲突返回忙或版本冲突，不能在 IPC 回执丢失时直接重放。
- 长任务落库后才返回任务 ID。排队、运行、等待网络、暂停、需确认、成功、失败、取消是可观察状态。退出客户端不取消托管任务。重启时按检查点恢复，已失效的批准不复用。

## 演进与验收

P7 长任务由同一 CLI 启动的独立无界面进程托管，SQLite 保存请求、状态和逐项结果，按任务 ID 互斥。中断后由原身份手动恢复，单项运行期间不强制终止。尚未实现自动重启、统一写路由或 MCP 原生 Tasks 扩展。

当前 Windows 后台支持计时和控制请求。按档案路径和用户 SID 确定命名管道，管道限制为本机当前用户，协议和档案标识必须匹配。客户端核对服务进程所属用户。收到回执前失联时不自动重放。权限设计参考 [Windows 命名管道访问控制](https://learn.microsoft.com/windows/win32/ipc/named-pipe-security-and-access-rights)。本地短事务继续由 SQLite 协调。

P0 在进程内提供统一入口，先验证实际可观察的增删改查、错误和持久化。后续 GUI、IPC、MCP 作为适配层，仅增加各自的连接与协议测试。应用版本与数据库、同步、快照、CLI、Agent API 版本分别协商。
