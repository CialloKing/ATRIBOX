# 15 Agent、审批与任务

## 选择入口

本机用户在受信终端直接使用 CLI，未提供凭据的普通 CLI 有档案所有者权限。助手应通过受控宿主连接 [MCP](14-mcp.md)，或由宿主固定程序、档案目录和环境后调用受限 CLI。不要把能改环境、重新启动任意程序或直接打开数据库的终端当作授权边界。宿主须隔离所有者终端、个人文件、凭据和数据库。MCP 默认会读取本档案的普通作品，限制访问范围时需明确签发凭据。

随安装提供 `skills/atribox/SKILL.md`。先查看 `agent capabilities --json` 和 `schema show --operation game.update --json`。权限分为 read、write、approval 和 owner。owner 操作仅开放给本机用户。操作定义还给出预览、游戏停止、异步和撤销支持。作品修订与快照、会话修订相互独立。

## 授权

以下 PowerShell 在档案所有者的终端执行。示例只允许访问一个已核对的作品，授权 30 分钟。`$profileDir` 和 `$gameId` 需指向选定档案和作品 ID。

```powershell
$cli = '.\atribox-cli.exe'
$grant = (& $cli --data-dir $profileDir agent grant --game $gameId --ttl 1800 --operation game.list --operation game.show --operation game.update --operation game.remove --yes --json | ConvertFrom-Json).data
```

只把 `$grant.token` 交给受信宿主，注入助手子进程的 `ATRIBOX_AGENT_TOKEN`。它只在签发时返回一次，数据库保存摘要。不要把令牌放到模型上下文、命令参数或日志。审批终端保持独立。用 `agent grants` 核对范围，用 `agent revoke --id <授权ID> --yes` 撤销。每次请求和各任务项均重查身份。已开始的单项操作可以完成。

- `--operation` 可重复，授权时长 `--ttl` 为 1 至 2592000 秒，默认 3600。未限定作品时，已授予的普通操作作用于整个档案。作品限制在列表计数和分页前生效。
- 新建作品用 `game.add`，不可同时限制已有作品。登记程序、扫描、添加安装实例、重新定位和规则导入需要 `--root` 指定的绝对目录。助手仅扫描目录。规则文件与新存档根须在授权内。助手导入不支持注册表。若指定根，访问已有存档文件也受此限制。
- `approval` 操作须限定 `--game`。同步另需 `--remote`，绑定目标内部 ID。`sync.run` 必须提供授权作品的安装实例，可用 `--modules` 限定时间或存档，全库和批量范围由本机所有者操作。同名重建后要重新授权。本体传输和目标配置仅供所有者使用。
- 可用 `--preapprove` 在当前范围和时效内预授权，仍需先预览。移出作品和解绑单个安装实例始终独立审批。助手无法自行批准、拒绝计划或签发凭据。

## 一次性审批

1. 助手以 `--dry-run` 预览，例如 `game remove --id <作品ID> --if-revision 3 --dry-run --json`。保存返回的 `plan_id`、`expires` 和 `approval_state`。启动还需指定安装实例。Windows 启动预览另返回 `preset_id` 和 `preset_review`，确认时将它们作为 `--preset` 与 `--preset-review` 原样带回。未信任或已变化的方案须由本机用户先审阅处理。
2. 所有者在独立终端用 `agent plans --json` 查看请求、对象、变更和有效期。用 `agent approve --id <计划ID> --yes` 批准，或用 `agent deny --id <计划ID> --yes` 拒绝。已预授权的计划直接进入 approved。
3. 助手保持原参数，移除 `--dry-run`，传 `--approval <计划ID> --yes`。只有同一授权能使用计划。凭据与计划同时有效才可执行，计划最长 600 秒。缺权限退出 5，缺批准退出 6，参数或数据变化退出 7。执行前先核销计划，执行失败后需重新预览。
4. 恢复额外核对存档内容、规则和目标快照。本机用户继续使用 `save restore` 或 `save recover` 返回的 `plan` 和 `--plan`。助手的 `plan_id` 由审批服务另行签发。同步复核本地记录修订和目标批次或 Git 引用。预览后的新变化需要再次确认。

启动方案管理命令仅限本机 CLI 所有者。`preset import` 保存为未信任方案，`preset trust`、`preset revoke`、`preset default` 和 `preset remove` 都要求 `--yes`。Agent 无权信任方案；遇到 `PRESET_UNTRUSTED` 时停止启动并请本机用户处理。助手的启动审批还绑定方案 ID 和审阅指纹，预览后发生变化时必须重新开始。

## 幂等、任务和事件

写入可传 `--idempotency-key`。同一身份重试同一业务操作和参数时，复用已成功的结果，参数不一致返回 `IDEMPOTENCY_CONFLICT`。明确失败的请求可按原参数重试。若进程在执行和写回执之间中断，`REQUEST_IN_PROGRESS` 表示结果不确定，先查实际数据与审计。不要换键盲目重放。管理命令、同步目标配置和嵌套批次不保存单项回执。

- `--async` 先提交持久化任务，再启动同一 CLI 的无界面工作进程。助手另需 task.get。任务提交键可复用任务 ID。批量输入最多 10000 项，各项单独落库。没有自带幂等键时，工作进程按任务 ID 和位置派生。
- `task list`、`task get --id <任务ID>` 查看状态、总量、完成数、失败数和逐项结果。用 `task get --id <任务ID> --wait --timeout 60` 等待。超时返回 15，后台继续。失败的任务仍可查询成功，请检查 `state` 与 `results`。
- `task pause`、`task resume`、`task cancel` 和 `task retry` 均传 `--id`。暂停和取消在单项边界生效。原身份可以恢复中断或暂停的任务，失败重试跳过已成功的项。取消保留已完成的修改。系统重启后手动恢复，失效的授权不自动续期。
- `events list --after 0 --json` 每页最多 500 项。用 `events subscribe --after <sequence> --timeout 60` 持续读 JSONL，断线按最后序号续读。可用 `--kind task.succeeded` 等筛选。事件包括会话启停、快照创建、目录候选变化、自动化同步与资料变更、冲突及任务状态。助手用 events.list 轮询。

## 诊断与审计

`doctor run` 默认只读，检查数据库、安装实例、待恢复日志和快照对象。加 `--full` 做完整校验。仅显式指定 `--remote` 时访问目标，检查可能更新本机传输缓存，不执行发布或恢复。查看 `issues` 中的问题码、对象和修复建议。

`agent audit` 查询写操作、助手预览与越权拒绝。助手获权后仅能查本授权记录。审计只保存内部 ID、操作名、字段名、来源、结果码和时间。自定义请求 ID 仅小写 UUID 原样保留，其余保存摘要。任务输入和结果、待审批内容、幂等结果和撤销前值单独保存在本机档案，可能含作品和路径，须保护整个档案。

所有者可对 `undo_available=true` 的作品标题、状态和手工资料修改执行 `agent undo --id <审计ID> --yes`。撤销会再次检查作品修订。恢复存档后可通过 `previous_id` 找回恢复前快照。移出作品、启动和已发布的远端变更不支持此撤销命令。
