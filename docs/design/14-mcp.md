# 14 本地 MCP

从可信宿主启动 `atribox-cli --data-dir <档案目录> mcp serve`。进程只使用 stdin 和 stdout，按行读写 UTF-8 JSON-RPC 2.0，关闭输入即退出。后台任务有独立进程。无需网络端口、Qt 或脚本运行时。

Windows 桌面的存档监控由玩家在本机授权并确认候选目录或文件。通过 MCP 启动游戏不会触发桌面的自动监控或申请管理员权限。`rule.observe` 只提供授权范围内的前后采样，不能订阅系统文件事件或监听用户目录。对比结果中的 `candidates` 是变动文件，`directories` 是据此推断的[目录候选](08-save-management.md#选择存档目录)。`matched_save_files` 表示同一目录中符合存档特征的变动文件数。`confidence` 为 `high` 时仍需玩家确认，选择整个目录前需单独核对递归备份范围。

支持 [MCP 2025-11-25 初始化](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle) 和 [stdio](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)，也可协商 2025-06-18。客户端先发送 initialize 和 notifications/initialized。支持 ping、tools/list、tools/call、resources/list、resources/templates/list 和 resources/read。每行最多 4 MiB，嵌套深度至多 64。请求逐个执行，通知没有回执。

## 权限与工具

`doctor_run` 和 diagnostics 资源提供只读诊断，省略本机设备 ID 与安装路径。按作品授权时仅检查范围内的安装和快照。读取 `issues[].repair_preview` 了解建议操作及影响，诊断不会代为修复。数据库打不开时检查 `error.details`。

传 remote 或 full 需要授权。按作品授权的远端检查只返回仓库身份。具有整个目标读取范围时，可用 remote_id、scope、edition_id 和 object_id 定位[存档与同步问题](16-error-recovery.md#存档与同步)，诊断不返回远端作品标题和原始引用名。

GitHub HTTPS 认证由宿主的 Git 与 GitHub CLI 处理。Windows 上的 Git HTTPS、WebDAV 和 S3 沿用宿主进程的代理环境变量和[系统代理](13-cli.md#系统代理)。工具失败时依据 `error.code` 和 `retryable` 判断下一步，`message` 是脱敏提示。不要向玩家索取令牌、代理密码或原始 Git 输出。参阅 [Git 同步错误](16-error-recovery.md#git-同步错误)。

桌面命令面板不授予 MCP 调用权限。工具以当前连接的 `tools/list` 为准，桌面专用的 `ui.*` 动作不提供工具。

本体上传与导出仅由所有者在桌面或 CLI 操作。MCP 常规同步不会附带本体。

获准读取整个目标时，`sync_inspect` 的 game_storage 按作品统计占用，Git 另有按版本统计的 scopes。限定作品的授权仅返回仓库身份。独立的 Git 历史清理仅供所有者在桌面或 CLI 预览和确认。

规则导出由所有者在桌面或 CLI 执行。获准使用 `rule_import` 时，核对 resolved 中的本机位置和 expire_after_next 中下一次新建自动快照时预计淘汰的 ID，单个位置的错误用 roots 下标定位。导入仍须遵守授权目录和审批范围。

已获备份权限时，`save_backup` 传 dry_run 为 true 可查看当前安装实例各根的 included、excluded 和总字节数。预览省略根的绝对位置，执行时重新采集。

`save_list` 与快照资源的 sync 只返回授权绑定的同步目标。未绑定目标时为空数组。checked_at 是本机上次确认该快照状态的时间，列出时间线不访问远端。

会话、快照移除及同步删除仅由本机所有者确认。MCP 不提供 `session_remove`、`save_remove`，同步授权不能代替删除确认。常规同步结果的 range.sessions 按传输方向单列已标记删除的会话修订数，含义与 [CLI](13-cli.md) 一致。受限凭据看不到跨目标汇总字段 remote_deleted。

已授权的 Git 同步沿用本机目标的会话和存档加密范围。MCP 不接收解锁密码、密钥文件或恢复材料。认证失败时停止操作，由本机所有者核对加密范围和凭据。

个人游戏库清单 `sync.library-list` 和同步 `sync.library` 仅限本机所有者，不提供 MCP 工具。常规同步和目标检查均跳过 library 资料批次，授权同步会话或存档不会附带评分、个人标签和笔记。

受限 Agent 执行 `sync_run` 不返回所有者预览的 `metadata_sources` 和 `metadata_ready`，不会触发桌面的资料补全，也不会为已登记作品追加资料站关联。玩家可通过同步中心或所有者 CLI 接收游戏时间并[按已确认的来源补全资料](05-metadata.md#接收同步作品后补全资料)。

`sync_run` 必须指定获授权的 `remote` 及 `installation`，可传 `modules=sessions` 或 `modules=saves` 缩小范围。工具只展示当前授权可用的参数。全库、作品、分类、版本、未同步和已修改范围，以及 `sync status`、`sync check` 和后台策略留给本机所有者。普通 `sync_run` 与本机共用跨目标转发检查。来源的有效下载授权纳入审批摘要，变更后返回 PLAN_CHANGED。审批和返回值均不提供其他目标的本机来源 ID。

未设置令牌时提供本机只读查询，包括作品、离线资料、会话、快照列表和本地基础诊断。作品详情省略程序路径。若只允许读取部分作品，请由宿主配置[限定作品的授权](15-agent.md)。设置 `ATRIBOX_AGENT_TOKEN` 后只提供授权清单中的操作，不叠加默认权限。令牌无效、撤销或到期后拒绝请求。客户端无法通过参数改变身份、档案或权限。授权管理、凭据配置和密钥操作不提供 MCP 工具。

经授权的 `library_scan` 仅扫描授权范围内的目录。启用 `steam` 也只读指定库，助手无法启用跨库扫描或取得清单中的其他库路径。普通扫描按目录、Steam 按 AppID 分组。助手登记安装实例不会读取 Steam 账号配置。`play_seconds` 可以包含所有者本机已导入的历史时长。`steam_games` 给出作品建议，`steam_installations` 列出现有安装实例。只授权单部作品时省略关联 ID。

未登记的候选可预选 `executable`。`requires_selection` 为真时该路径只供预览，请用户从 `programs` 指定一个。`skip_reasons` 中的 `no_valid_program` 表示没有可用程序。可用 `include_tools: true` 复查疑似维护工具，`auxiliary` 标记当前预览的程序是否疑似工具。扫描不会自动联网或创建作品。单独扫描程序或快捷方式请使用桌面或档案所有者 CLI。`game_add` 仍需传入确认后的标题。

`metadata_show` 仅查询本地资料。联网搜索需要授权 `metadata.search`。从 `tools/list` 中 `metadata_search` 的 `inputSchema.properties.source.enum` 读取已注册来源。选择 `erogamescape` 时，查询发送到 NextMoe，返回目录标题和批评空间评分。`touchgal` 需要宿主预先[配置个人令牌](13-cli.md)，不要把凭据作为工具参数。关联和刷新分别需要 `metadata.bind` 和 `metadata.refresh` 权限，按敏感操作流程预览和确认。`metadata_refresh` 可指定 `field`，候选及审批只含该字段的更新，缺项返回 `SOURCE_FIELD_MISSING`。

桌面关联作品窗口先列出库内同名和别名匹配，联网预览只读。MCP 可用 `game_search` 的 `exact_title` 检查已入库作品。Agent 应按授权调用 `metadata_search`，核对候选后再使用 `metadata_bind` 的预览与审批流程。

当 `source` 为 `bangumi` 时，`metadata_search.query` 可用标题、别名、数字 ID 或[作品链接](05-metadata.md#已接入的来源)。纯数字标题加 `title:` 前缀。`metadata_bind.external_id` 也接受作品链接，预览中的 `external_id` 仍为规范数字字符串。关联审批使用预览时的原始参数。

`vndb`、`vndb-release`、`steam` 分别保存 VNDB 作品号（`v`）、发行号（`r`）和 Steam 商店 AppID。关联发行资料不改变本机安装实例的启动方式。`ratings` 按站点列出来源、原值和满分，未知满分为 `null`。`ratings.steam` 表示 Metacritic 分数。VNDB 详情的 `cast` 逐行列出角色与声优，`portraits` 逐行以制表符分隔角色名和图片地址。MCP 不下载这些图片。

`metadata_bind` 可用 `also` 字符串数组追加已核实的条目，例如 `["vndb:v27448"]`。每个来源只能指定一次。审批涵盖 `candidates` 全部条目及 `merged` 合并预览。任一条目失败或外部 ID 冲突时整组不写入。`references` 只供核对，空字符串表示多个编号。档案级来源偏好由本机所有者在桌面或 CLI 调整，不开放给 MCP。

本地卸载 `game uninstall` 与原地恢复 `sync restore-game` 仅限本机所有者。助手没有改写本体文件的工具。

使用 `stats_transfers` 需要单独授予 `stats.transfers` 和指定同步目标。查询时传匹配的 remote 和 year。限定单部作品的凭据不能查看整批流量。

使用 `stats_storage` 需要单独授予 `stats.storage`。只返回可见作品的档案统计，限定作品时必须指定匹配的 game。安装目录扫描仅由本机所有者主动执行。

P8 新增的 route_list、screenshot_list 和 stats_year 需要宿主显式授予对应的 route.list、screenshot.list 和 stats.year。限定作品的年度查询必须传匹配的 game。同时具备 `screenshot.list` 和 `save.list` 权限才能从任一列表取得关联 ID。快照列表不返回剧透截图。关联和解除关联仅由本机所有者执行。MCP 不提供截图原图传输。助手不能展开剧透、解锁、变更隐私、传输隐藏作品或向文件导出报告。读取范围在分页和计数之前生效。

`game_update` 需要对应作品的写入权限和 if_revision。传 `dry_run=true` 可核对 changes 中标题、游玩状态的 before 和 after，提交时沿用该修订并去掉 dry_run。响应的 object_id 和 retryable 可用于逐项核对。

`game_launch` 创建本机进程后会将作品标为 `playing`，保留 `completed`。启动后如需编辑，使用返回的 `revision`。Steam 请求由后台在发现实际进程时更新状态，编辑前重新读取作品。

设备创建、改名和切换仅限所有者，MCP 不提供设备管理。设备切换会撤销原有授权，需重新获取授权后读取当前安装实例。

外部账号登录和令牌管理、Bangumi 账号与收藏操作仅限本机所有者，不注册为 MCP 工具。Bangumi 和 VNDB 的公开查询不携带个人令牌。Windows 宿主已登录时，`nextmoe`、`erogamescape` 和 `hikarinagi` 的资料查询沿用对应的本机授权。TouchGal 检索使用宿主配置的凭据，不接受工具参数传入令牌。

个人记录需分别授权 `review.show` 和 `review.set`。使用 game 限定作品，写入时传 if_revision，tag 是字符串数组。comment 是短评，note 是作品笔记，两者独立保存。默认只读入口不提供个人记录工具。写入是完整替换，须保留玩家未要求修改的其他字段。

`game_search` 的 query 在本地检索，支持全拼、首字母和按顺序出现的标题片段。`exact_title=true` 仅匹配完整标题、译名或逐行别名，保留字符归一化。完整命中优先，同一级按 sort 排列。不发起资料站查询。`game_list` 和 `game_search` 的 fields、filter、sort 和 cursor 沿用 [CLI 查询校验](13-cli.md)。无匹配时也会拒绝未知字段。

`game_list` 和 `game_search` 共用组合筛选。installed 为 yes/no，source 为已关联站点，rating_min、rating_max、seconds_min、seconds_max 为整数，released_from、released_to 为年、年月或完整日期。personal_tag 和 site_tag 分别传标签数组，personal_mode 和 site_mode 可选 all、any、exclude。范围包含边界，未评分或未知日期不匹配对应的范围。

Windows、Linux 和 macOS 均提供 `game_launch`。Linux 和 macOS 只接受 direct，预览的 `preset_id` 为 `direct`，`preset_review` 绑定本机可执行文件内容。Windows 还支持本机已信任的具名方案。对标准 Steam 安装执行登记、重新定位或 Windows 启动时需读取对应的安装清单，若凭据限制了本机目录，授权范围需包括 `steamapps`。确认调用须保留安装实例、作品修订、方案 ID 和审阅字段，整体再经过启动操作的独立审批。受限 Agent 不能导入方案或授予方案信任。`preset.*` 管理操作只对本机 CLI 所有者身份开放，不会出现在 MCP 的 Agent 工具清单中。Windows 自定义方案未信任或其程序摘要变化时，`game_launch` 会拒绝启动。Linux 和 macOS 启动不自动创建会话或计时。

授权 `game.developers` 后可用 `game_developers` 列出当前范围的开发商、数量和作品 ID。`game_list` 与 `game_search` 支持用 developer 全名筛选，先限定作品权限再分组和分页。

分类查询和成员增删需分别授权 `collection.list`、`collection.add`、`collection.drop`。限定作品时须传匹配的 game，返回的列表和数量仅包含该作品的关系。增删成员可传 `if_revision` 复核作品修订。新建、改名、排序和删除分类仅向本机所有者开放。

工具名把 CLI 操作名中的点号和连字符换成下划线，如 `game.show` 对应 `game_show`。发现结果带输入输出 Schema、只读及破坏性提示、原始操作名和权限。以实际清单为准。服务端在执行时独立核验。以下为初始化后的查询示例。

```json
{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"game_list","arguments":{"fields":"id,title,status,revision","limit":20}}}
```

同步协议 v1 的 `sync_run` 预览返回 remote_game 与 identity_match。通过 remote_game 确认作品归属，remote_edition 另行指定兼容版本。限定作品的授权不返回其他候选，审批仅覆盖所选安装实例对应版本及本次选定模块。sync import、sync merge、sync unmerge 仅供本机所有者使用，不作为 MCP 工具开放。

标准目标的预览还返回 direction、scope、trigger 与 range。手动目标仍需逐次指名，停用目标拒绝访问。审批后改变策略需要重新预览。`retry` 表示 Windows 常驻后台可重试所有者授权的普通同步故障。`changes` 还允许本机会话与快照变更排队。助手执行的变更不会触发自动排队，获批的同步失败后需重新预览审批。两种模式均按传输时的当前数据计算范围。目标策略和作品同步限制仅由所有者修改。普通同步的预览使用二者交集，范围改变后须重新预览。MCP 不提供修改入口或后台队列详情。

启动前选择进度的 `sync progress` 仅供 Windows 所有者使用。MCP 的启动操作不访问远端或恢复进度。取回与恢复仍须按各自权限独立审批。

工具在 `structuredContent` 返回与 CLI 相同的版本化结果，另带兼容用的文本副本。业务失败时 `isError=true`，请读取 `error.code`、`exit_code` 和 `retryable`。未知方法、未知工具或非法协议结构返回 JSON-RPC 错误。使用 `async=true` 提交已开放的业务操作，需同时授权 `task.get`。用 `task_get` 查询已提交任务。当前未协商 MCP 原生 Tasks 扩展。

只有 Windows 能核实游戏进程已退出。Linux 不提供 `save_restore` 和 `save_recover` 工具，仍可按授权列出、比较和备份快照。

## 按需资源

| URI | 需要的操作 | 内容 |
|---|---|---|
| `atribox://library` | game.list | 作品 ID、标题、状态和修订 |
| `atribox://games/{id}` | game.show | 单个作品及版本和安装实例 |
| `atribox://sessions/{game}` | session.list | 作品会话 |
| `atribox://saves/{installation}` | save.list | 安装实例所属版本的快照 |
| `atribox://diagnostics` | doctor.run | 本机基础诊断 |
| `atribox://tasks`、`atribox://tasks/{id}` | task.list、task.get | 当前授权的任务摘要与逐项结果 |

资源返回 application/json。列表资源取授权后前 50 项，后续使用对应工具并传入 `meta.next_cursor`。资源读取时再次检查权限，越权和不存在统一返回不可用。暂不提供订阅推送，可用 `events_list` 轮询授权事件。

数据库副本包含整个档案。MCP 不提供 database 工具或备份资源，凭据也不能授予该权限。数据库格式版本或结构不匹配时返回 `UNSUPPORTED_SCHEMA` 并保留原件，由档案所有者用匹配的程序或在新档案中恢复。助手不能替换或删除原库。
