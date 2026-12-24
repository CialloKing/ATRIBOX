# 09 Git 数据仓库

数据仓库由玩家配置，与源码仓库独立。使用 PATH 中的系统 Git，通过参数数组调用底层对象与引用命令。每个目标使用独立的本地裸仓库缓存，无需切换玩家工作树。Git 不可用时仍可使用本地游戏库。Git 与标准存储共用[模块、范围和后台策略](13-cli.md#按模块和范围同步)。本地裸仓库已验证，未逐个验证托管平台。

## 使用方法

请先准备独立的空白私人 Git 仓库。支持已初始化的本地裸仓库绝对路径、HTTPS 和 ssh://git@主机/仓库 地址。不要在地址内填写令牌。

支持 SHA-1 和 SHA-256 仓库。首次访问空远端时，ATRIBOX 从 Git 协议协商中读取对象格式。已有数据时按 main 的对象 ID 长度核对。本机缓存格式不匹配时，重新预览会自动选用独立的匹配缓存，原缓存、目标配置和本机游戏数据保留。无需手动创建提交或重新添加目标。

使用 `https://github.com/所有者/仓库.git` 时，在本机运行 `gh auth login --hostname github.com` 登录。ATRIBOX 优先让 Git 通过 PATH 中的 GitHub CLI 取得凭据，适用于首次检查、拉取和推送。未安装 gh 或 gh 未提供凭据时沿用系统 Git 登录。服务端拒绝已有凭据时不会换账号重试。SSH、非标准端口和其他站点保持原配置。同步仍需要系统 Git，无需运行 `gh auth setup-git`。

Windows 上的 HTTPS 仓库沿用资料检索的[系统代理](13-cli.md#系统代理)。首次检查、拉取、推送、凭据回退和推送后的引用核对使用同一目标的代理。ATRIBOX 通过联网子进程的环境传递系统代理，不改写 Git 配置。

以下示例使用临时裸仓库同步游戏时间。请在测试档案中运行。

```powershell
$repo = Join-Path $env:TEMP ('atri-private-' + [guid]::NewGuid() + '.git')
git init --bare $repo
& $cli remote add --name private --url $repo --keep 3 --yes
& $cli sync run --remote private --modules sessions --selection all --dry-run --json
& $cli sync run --remote private --modules sessions --selection all --yes --json
& $cli sync inspect --remote private --json
```

常规操作按目标串行。一次全库请求共享一份远端状态、作品与版本绑定索引、外部 ID 索引和会话清单。先逐作品核对全部选中版本，隔离需要确认的作品，再合并其余记录。主分支的变化通过一次 `git fast-import` 写入，按设备和月份保留没有变化的对象。默认使用一次条件原子推送。没有内容变化时跳过提交和推送。获取前后及推送回执仍需核对引用，遇到并发变更会重新读取，最多尝试四次。

仅时间模式用 `--no-tags` 明确获取 `main`，不获取 `saves` 或快照标签，也不读取本机存档规则、目录或快照。全库下载自动登记远端作品和版本，无需安装游戏。仅存档模式不解析、合并或重写会话文件。Git 获取 `main` 时仍会传输该分支可达的对象。普通同步不覆盖游戏目录。

## 加密会话与存档

使用 [remote keygen](13-cli.md#标准存储与密钥) 生成密钥和独立恢复文件。在桌面选择“添加目标 → Git → 客户端加密”，选择范围和本机密钥。凭据名仅用于查找解锁密码。CLI 可给上例的 `remote add` 加上 `--encrypt sessions,saves --key-file D:\Keys\private.key`。

| 范围 | 客户端加密内容 |
|---|---|
| none | 默认不加密 |
| sessions | 会话、时长、修订和会话删除标记。存档仍可读 |
| saves | 存档文件、分块与清单。会话仍可读 |
| sessions,saves | 同时保护上述两类数据 |

首次启用请用空白私人仓库。每个模块首次发布时确定加密设置。后续访问该模块需要匹配的加密设置和数据密钥，未选择模块的校验值原样保留。只加密存档时，查看端可以不配置密钥，添加目标时选 `--scope sessions --direction download`。如果会话也加密，查看端需加上 `--encrypt sessions --key-file <本机密钥文件>`。已有明文历史不会被追溯加密。

汇总清单、各快照清单、文件和分块在写入 Git 对象前加密。快照树只按 `data/0` 等编号排列密文，认证清单把原路径和分块顺序对应到对象 ID。读取时核对仓库、快照和树中的对象映射，再校验恢复内容。已认证的相同内容可以复用同一密文，未变化的索引也复用原对象。单标签下载仍须读取 main 核对仓库、密钥和删除记录。

启用会话加密时，按设备和月份分组后加密，路径改为与该仓库和分组绑定的标识。只更新有变化的组。读取时认证路径和内容，再核对各条会话所属的分组。

作品与版本身份、统计归属合并事件、快照删除标记、引用名、提交时间、对象数量与大小仍可见。受管引用只包含固定名称和 UUID。解锁失败或内容异常时停止操作，保留本机进度。请另行保护本机档案及导出的明文文件。

## 同步协议 v1

主分支的 `atribox.json` 和汇总分支的 `manifest.json` 均使用 `protocol_version=1`。协议版本不匹配时返回 `UNSUPPORTED_SYNC_PROTOCOL`，保留仓库及引用。

第二台设备独立登记作品后，先运行 `sync run --dry-run`。已有绑定、同一 UUID 和已确认的外部 ID 必须指向同一作品。任何来源出现矛盾都返回 `IDENTITY_CONFLICT`。同名、别名、开发商和日期、程序摘要仅供核对。用 `--remote-game <作品 ID>` 确认同一作品并保留独立版本，或用 `--remote-game new` 确认分开。仅在确定存档兼容时传入 `--remote-edition <版本 ID>` 共用该远端版本。成功后保存映射。预览只使用本地 Git 缓存，不发布或修改时间线。

- `atribox.json` 包含 format、protocol_version、repository_id、sessions_initialized 和 saves_initialized。两个标记分别表示相应模块是否发布过。加密模块还保存与仓库及模块绑定的校验值 sessions_key、saves_key。只选择一个模块时仍核对仓库身份和头部结构。
- `deletions/<快照 UUID>.json` 在 main 中保存显式删除的版本 ID、父快照 ID、修订和删除设备。单标签取回同样先核对 main。分步发布中断后，即使旧汇总或标签仍在也不能重新导入该快照。下次同步只清理与已知子树匹配的受管标签。目标的自动淘汰不写入 main。
- `games/<作品 UUID>/identity.json` 包含标题、原名、别名、开发商、发行日期、创建时间和已确认的外部 ID。沿用 11 个资料源的校验规则，鲲 Galgame 的本机 nextmoe 对应协议 kungal。ID 数组目前每来源接收一个字符串，缺失的来源可以在后续同步补齐。
- `games/<作品 UUID>/editions/<版本 UUID>.json` 保存版本名、Steam AppID、独立的 save_compatibility_id 和可用的程序 BLAKE3 摘要、长度。仅尝试读取不超过 128 MiB 的已登记程序。无摘要时照常同步。
- 会话存放在 `sessions/<设备 UUID>/<年月>.jsonl` 或加密后的 `sessions/<分组标识>.bin`，按版本索引原始会话，保留修订与删除标记。作品范围可以接收该作品的其他远端版本与会话，不创建安装实例。选择版本、安装实例或待办时只同步指定版本。快照始终按版本隔离。首次并发发布失败会重新读取目标并重新匹配。
- `sync inspect` 返回 identities、releases、版本归属 editions 和按作品计的 playtime。elapsed_ms 累加每条未删除会话的最新修订。只按会话 UUID 去重，不按时长猜测来源。

sync download 另接收 --id 快照 ID，可在汇总分支不可用时只读取 main 和指定标签。下载进入时间线，恢复到游戏目录仍需[单独确认](08-save-management.md)。自动和手动快照参与同步，恢复前生成的回滚点留在本机。冲突分支受保护，手动锁定的快照也不参与普通数量淘汰。

sync inspect 返回 logical_bytes、按内容 Blob 去重的 unique_bytes、引用可达对象的本地磁盘占用 reachable_bytes 和全部缓存文件的 cache_bytes。未取得托管方统计时 remote_physical_bytes 为 null。anomalies 中 missing 表示标签缺失，mismatch 表示内容冲突，orphan 表示未被汇总确认，cleanup_pending 表示尚未清理。

Git 的 scopes 以远端版本 UUID 为键。每个版本列出快照数、逻辑与去重字节数、内容 Blob 数、可达字节数和异常标签数。版本可达对象从汇总中的快照子树与该版本的受管标签共同计算，缺少标签时仍计入子树。跨版本共享的对象在各自范围内各计一次。目标总量直接从受管引用计算，包含 main 和汇总开销，不能把各版本相加代替。缓存以整个目标为单位。

## 按版本清理 Git 历史

在桌面检查 Git 目标，选择远端版本后点“预览清理”。CLI 使用 `sync inspect` 返回的远端版本 ID。先运行预览，核对 remove 列出的快照 ID、before 与 after 以及异常标签。确定后再执行第二条命令。

```powershell
$plan = & $cli sync clean --remote private --remote-edition $edition --keep 3 --dry-run --json | ConvertFrom-Json
& $cli sync clean --remote private --remote-edition $edition --keep 3 --sync-state $plan.data.sync_state --yes --json
```

省略 --keep 时使用目标的保留数，默认每个版本 3 份自动快照。指定的数值仅本次生效。按快照父链从各分支末端回溯，手动、锁定及未解决的分叉快照另计。本机已锁定但还未同步的快照也受保护。清理不会上传本机记录、下载快照到时间线或改写本机存档。

预览只更新独立的本地 Git 缓存。确认时复核目标、版本、保留数、受管引用和本机锁定。变动后返回 PLAN_CHANGED，需重新预览。标签缺失或冲突时先诊断。确认后有条件地更新无父汇总，并仅移除该版本中已核对的过期标签。孤立标签和其他引用保留。

reachable_bytes_before 与 reachable_bytes_after 使用本机 Git 对象布局估算整个目标的受管引用可达体积。托管端可能另有引用、保留期和回收策略。remote_reclaimed_bytes 为 null 表示实际回收量未知。

## 新设备导入作品

桌面打开“同步中心 → 检查与导入”，添加或选择目标，检查后选择作品并预览。也可运行以下命令，确认后将 --dry-run 替换为 --yes。

~~~powershell
& $cli sync import --remote private --remote-game $game --dry-run --json
~~~

导入按原始作品身份读取标题、外部 ID、版本和会话。桌面会按已确认的 ID [向资料站补全详情和封面](05-metadata.md#接收同步作品后补全资料)。已有作品请使用普通同步。导入不下载存档，不创建安装实例。用“关联程序”将本机程序登记到对应版本后再取回快照。

## 重复作品的统计归属

Git 目标已有两条独立作品时，本机所有者可先用以下命令预览，核对后将最后的预览开关替换为 --yes。

~~~powershell
& $cli sync merge --remote private --source-game $source --target-game $target --dry-run --json
& $cli sync unmerge --remote private --merge-id $merge --dry-run --json
~~~

正式合并返回 event.merge_id。main 的 merges 目录每次追加一份以事件 UUID 命名的 JSON，撤销记录用 undo_of 指向生效的合并。sync inspect 的 canonical_games 表示最终归属，playtime 按归属汇总。不会移动本机记录、改绑外部 ID、合并存档或重写历史。存在互相指向、重复归属或无效撤销时停止。

## 引用不变量

| 引用 | 可达内容 |
|---|---|
| main | 按设备和月份组织的会话记录、相应修订与删除标记、仓库、作品与版本身份 |
| saves | 单个无父根提交。汇总清单和所有保留快照的完整子树 |
| saves 范围下的每个 Tag | 一个不可变无父提交。其根树等于汇总中该快照的子树 |

```text
refs/heads/main                             M1 ─ M2 ─ M3
refs/heads/saves                            R  (parents = 0)
                                              ├─ manifest
                                              ├─ snapshot A ── tree A
                                              └─ snapshot B ── tree B
refs/tags/saves/<edition-id>/<snapshot-id>   A  (parents = 0) ── tree A
refs/tags/saves/<edition-id>/<snapshot-id>   B  (parents = 0) ── tree B
```

示例中 A 与 B 的 snapshot-id 不同。逻辑分叉写在快照清单，不给 Git 提交加父链。汇总直接复用快照树对象，只记录 Tag 名或提交 ID 不足以让内容从 saves 可达。只拉取 saves 可读取全部保留文件，重建 Tag 索引时仍须显式枚举命名空间。不得把旧根作为新根的父提交。对象 ID 按仓库格式处理，不假定固定长度。

Git 排除本体、绝对路径、完整元数据、评分、笔记、凭据、截图与封面。标题和上述身份字段在私人 Git 目标中可读。未加密的小存档保持可读文件布局，大文件默认切为 16 MiB 块，清单指示顺序、长度及校验值。禁用 Git LFS。相同内容复用 Blob，加密后以实际密文对象为准。

## 发布一次变更

更新使用 [Git 条件推送和原子推送](https://git-scm.com/docs/git-push)，主分支批量更新使用 `fast-import`，独立快照等提交和树分别通过 [commit-tree](https://git-scm.com/docs/git-commit-tree) 和 [mktree](https://git-scm.com/docs/git-mktree) 创建。

1. 获取最新 main、saves 和受管 Tag 的实际对象 ID，保存明确的旧值。核对仓库归属与格式，保留用户其他引用。遇到未知布局不重置分支。
2. main 按会话 ID、修订和设备合并记录，按设备和月份组织 JSONL。仅快进，失败重新获取。快照按逻辑祖先识别冲突，合并保留集，应用本目标的淘汰规则。
3. 为新的单快照树生成无父提交和唯一 Tag，再生成汇总树和无父根。内容和索引未变不推送。既有 Tag 指向不同内容时停止并诊断。
4. 优先原子推送。更新 saves 和移除每个过期受管 Tag 时分别指定预期旧 ID，新引用预期不存在。远端变化则重新获取、合并和重试，不无条件强推。
5. 远端不支持原子推送或引用数量超过单次命令预算时使用分步流程。先更新 main，分批创建新 Tag，随后带条件更新汇总。每批清理过期 Tag 前再次确认汇总。每批最多处理 96 个引用（Windows）或 512 个引用（其他系统），保留逐引用的旧值保护。并发写入可能使清理过时，无法保证安全时延后清理并重新对账。分支保护拒绝时提示配置问题。
6. 回执丢失时回读引用并对照待发布计划。汇总已生效但清理未结束时只补清理。未被汇总承认的孤立 Tag 先核对事务和冲突，不能直接删除。

## 验收

隔离环境准备两个克隆和真实裸库。验证根和所有 Tag 提交父数为零，单分支获取能重建全部保留快照，同一 Blob 只计一次。并发上传两条路线须都能恢复。删除旧快照时同时移出汇总和受管 Tag，核对独占对象的可达性。分别报告逻辑总量、去重内容量、本地可达对象体积、缓存和托管方提供的实际大小。不得承诺远端立即回收。
