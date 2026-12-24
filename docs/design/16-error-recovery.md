# 16 异常恢复与诊断

## 数据库

启动先验证应用标识、数据库格式版本和实际 SQLite 结构。遇到错误，保留原库及相关日志。用 [database list](13-cli.md#数据库备份与恢复) 查看备份，即使原库丢失或损坏也能恢复。能正常读取的作品可以用 game list --json 导出。Git 只有最小身份与记录和存档，不能重建全部个人资料。

已有档案首次打开写连接时按 UTC 日和周一开始的周检查备份。SQLite Online Backup 读取包含已提交 WAL 的一致视图，副本通过应用标识、格式版本、结构摘要、完整性和外键检查后才发布到 `atri.db.backups`。日、周、升级前分别保留 7、4、3 份。自动备份失败不打断计时，下次写入重试。重要操作前请手动备份并核实返回结果。备份未加密，文件名中的 BLAKE3 摘要用于检查损坏，只使用自己可信的副本。

恢复只接受[当前数据库格式和结构](03-database.md)，只写同卷暂存后发布的新档案。恢复时从原目录另行复制仍存在的封面、截图和校验通过的快照对象。数据库副本不包含这些文件、密钥、桌面偏好、游戏本体或实际存档，另行离线保存整个档案和恢复密钥。恢复不会触碰游戏目录。若有未完成的存档恢复，先核实现状再处理。

隐私状态和口令回到备份时点，可能重新显示后来隐藏的作品。旧助手凭据、待批计划、隐私同步权限和传输重试失效。中断会话按计时点收尾，未结束的任务取消。确认资料和隐私设置后再使用新档案，不要同时用两份档案管理同一安装实例。为保护损坏的原库，整库维护不向原库写入审计或幂等回执。

## 文件恢复

| 最后持久状态 | 重启行为 |
|---|---|
| 下载中 | 校验分块，重取失败项，原文件不动 |
| 暂存已验证 | 检查可用空间、来源修订和授权是否仍有效 |
| 已保存回滚点 | 核实每项旧摘要或注册表原值后开始替换 |
| 替换中 | 逐项核对日志和实物。无法判断的新变化进入人工处理 |
| 复核失败 | 按逆序补偿，保留失败证据和回滚副本 |
| 成功已提交 | 仅清理本次任务的临时内容 |

每步先保存意图再执行，完成后写回结果。重复恢复只处理未完成项目。写入期间防止游戏启动，外部进程出现时暂停。文件系统和注册表无法依赖同一个 SQLite 事务回滚。

## 诊断

`doctor run --json` 默认只读，报告 application_id、当前程序支持的数据库格式版本 schema_version、SQLite 运行库版本、PATH 中能否找到 Git，以及检查的安装实例和存档对象数。本机所有者还能核对 device_id。只有配置了 Git 目标才把缺少 Git 列为问题。检查不运行游戏或 Git，显式指定 --remote 时才会访问同步目标。

每个问题包含 code、object_id、retryable、suggestion 和 repair_preview。按 repair_preview.operation 和 impact 核对操作及影响。诊断不会执行建议、迁移或重建数据库。空档案返回 absent。库损坏时返回 INVALID_DATABASE，格式版本或结构不匹配时返回 UNSUPPORTED_SCHEMA，属于其他应用时返回 FOREIGN_DATABASE。三者的退出码均为 11，诊断保留在 error.details 中。数据库权限不足返回 DATABASE_ACCESS_DENIED，退出码 5。

安装问题带作品、版本及安装实例 ID。EXECUTABLE_NOT_FOUND 时先检查磁盘，确认移动后预览 game.relocate。EXECUTABLE_ACCESS_DENIED 时核对读取和执行权限，EXECUTABLE_UNAVAILABLE 时检查占用或磁盘状态。均不改写原路径。默认执行 SQLite 快速检查，--full 执行完整检查并核对存档内容摘要。

### 存档与同步

`doctor run --remote home --json` 只检查指定目标。远端问题带 remote_id 和 scope。saves 的 object_id 对应快照，game 对应本体批次，能确认版本时附 edition_id。未知引用名不会出现在报告中。按作品授权时仅核对目标身份和该作品的本机数据。每个目标可单独检查，诊断不发布、不重试队列、不改当前存档。Git 获取可能更新本机缓存。

快速检查核对本机对象大小、标准存储的清单和块是否存在，以及 Git 汇总与标签的对应关系。加 `--full` 会读回标准存储的实际块，解密、解压并核对分块与整件摘要，也会逐件核对 Git 获取的快照内容。大目标可能产生较多流量。

| 问题码 | 建议 |
| --- | --- |
| MISSING_OBJECT、DAMAGED_OBJECT | 先对照另一份备份，在独立位置验证，保留现有存档 |
| OBJECT_ACCESS_DENIED、OBJECT_UNAVAILABLE | 分别检查权限或磁盘与文件占用 |
| TAG_MISSING、TAG_MISMATCH、SAVES_INDEX_MISSING | 对照汇总、版本和独立标签，保留双方内容 |
| TAG_ORPHAN、TAG_CLEANUP_PENDING | 分别核对未收录和待清理的引用，不自动删除 |
| REMOTE_AUTH_FAILED、CREDENTIAL_REQUIRED | 核对访问凭据和证书，修正后重查 |
| SYSTEM_PROXY_FAILED | Windows 无法读取[系统代理](13-cli.md#系统代理)。检查代理地址和自动配置脚本后重新预览 |
| REMOTE_PROXY_UNRESOLVED、GIT_PROXY_UNRESOLVED | 核对代理服务器的主机名和 DNS |
| REMOTE_PROXY_AUTH_REQUIRED、GIT_PROXY_AUTH_REQUIRED | 代理要求登录（HTTP 407）。核对代理凭据，保留同步目标和 GitHub 的登录设置 |
| REMOTE_PROXY_TUNNEL_FAILED、GIT_PROXY_TUNNEL_FAILED | 检查代理端口和目标站点的放行规则 |
| KEY_FILE_FAILED、PASSWORD_REQUIRED、AUTHENTICATION_FAILED | 核对本机密钥文件、密码和加密范围。可通过独立恢复文件执行 [remote rekey](13-cli.md#标准存储与密钥)。所有解锁材料丢失后无法恢复加密数据。若原密钥正确仍认证失败，请保留原件并检查备份 |
| REMOTE_UNAVAILABLE、GIT_REMOTE_UNAVAILABLE、GIT_TIMEOUT | 连接或挂载恢复后，按 retryable 重查该目标 |

### Git 同步错误

同步中心会显示错误码和建议。CLI 的 `error.message` 和批量结果的 `error.details.items[].error.message` 给出对应提示。历史记录只存错误码。修正后先用原模块和范围预览，尤其在推送超时或中断后核对远端是否已更新。

| 错误码 | 建议 |
| --- | --- |
| GIT_UNAVAILABLE | 安装系统 Git，确认 ATRIBOX 启动时的 PATH 能找到它。gh 只负责 GitHub HTTPS 登录 |
| GIT_OBJECT_FORMAT_MISMATCH | Git 缓存和远端使用了不同的对象格式（SHA-1 / SHA-256）。重新预览同步，若仍失败请核对目标地址和系统 Git 版本。无需清空远端或重置登录 |
| GITHUB_LOGIN_REQUIRED | gh 与系统 Git 都没提供凭据。在本机运行 `gh auth login --hostname github.com` |
| GITHUB_AUTH_FAILED | GitHub 拒绝 gh 的登录凭据。用 `gh auth status --hostname github.com` 核对当前账号和授权 |
| GIT_CREDENTIAL_REQUIRED / GIT_AUTH_FAILED | 前者缺少可用凭据，后者已有凭据被拒。分别检查系统 Git 的凭据助手和已保存的登录信息 |
| GIT_REPOSITORY_NOT_FOUND | 检查所有者、仓库名及私有仓库可见性。服务端可能用同一个 404 隐藏无权访问的仓库 |
| GIT_FORBIDDEN / GIT_WRITE_DENIED / GIT_SSO_REQUIRED | 分别检查读取权限、写入权限、组织单点登录授权 |
| GIT_PROTECTED_BRANCH / GIT_PROTECTED_TAG / GIT_RULE_VIOLATION / GIT_HOOK_REJECTED | 核对分支保护、标签权限、仓库规则集或接收钩子。保留原数据和保护规则 |
| GIT_SSH_KEY_REJECTED / GIT_SSH_HOST_UNVERIFIED / GIT_SSH_HOST_CHANGED | 分别核对账号公钥、首次连接指纹、变更后的主机密钥。指纹变化时先向管理员核实 |
| GIT_DNS_FAILED / GIT_PROXY_UNRESOLVED / GIT_PROXY_AUTH_REQUIRED | 分别核对仓库域名、代理域名和代理登录 |
| GIT_TLS_CERTIFICATE / GIT_TLS_FAILED | 分别检查证书链和 TLS 握手配置，保持证书验证开启 |
| GIT_RATE_LIMITED / GIT_SERVER_ERROR | 等待限流解除或远端服务恢复，按 retryable 重试 |
| GIT_TIMEOUT / GIT_FETCH_TIMEOUT / GIT_PUSH_TIMEOUT | 分别在列出引用、下载对象、推送更新时超时 |
| GIT_REMOTE_UNAVAILABLE / GIT_FETCH_FAILED / GIT_PUSH_REJECTED | Git 没有给出可识别的具体原因。分别检查远端引用、对象完整性、推送后的引用状态 |

## 本体文件变更

预览的文件、安装位置或存档规则变化时，重新预览并检查排除项。程序将原件改名至安装目录内独立的 `.atribox-work-<UUID>/old`，按原相对路径保存。未提交的变更遇到失败时反向还原。若出现 GAME_ROLLBACK_REQUIRED 或程序意外中断，不要启动游戏或直接删除暂存目录。先备份整个目录，核对 `plan.json`、原件和当前位置。目标已有其他文件时先另存这些文件，确认后再把原件放回相对位置。成功结果中的 `cleanup_pending` 表示变更已提交，指定暂存目录仍需核对清理。
