# 13 命令行协议

命令名为 atribox-cli，按领域和动作分层。标准输出只放结果，诊断与进度走标准错误。机器输出 UTF-8，无颜色。JSON 模式每次一个结果，JSONL 每行一个对象。没有交互终端时不得悬停等待输入。

桌面命令面板复用部分操作名。视图、封面裁剪等 `ui.*` 动作仅供桌面使用，自动化以当前身份的 `schema list` 为准。

## 已交付命令

| 命令 | 参数与行为 |
|---|---|
| version | 返回应用版本 version、数据库格式 database_schema_version、同步协议 sync_protocol_version、快照清单 snapshot_schema_version、命令行 cli_schema_version 和助手接口 agent_api_version，不创建数据库 |
| agent capabilities | 枚举已交付的业务操作，不声称后续模块可用 |
| database list | 列出本机数据库备份，原库损坏或缺失时仍可使用 |
| database backup | 手动保留副本。升级程序用 --before-upgrade 创建单独轮换的副本 |
| database restore | --id、--output，使用 --dry-run 或 --yes [恢复到新档案](#数据库备份与恢复) |
| daemon start | Windows 当前用户后台，按档案单实例，持续监听已登记的计时程序 |
| daemon status | 返回 running、pid、active 和 persistent。后台未运行时不会自动启动 |
| daemon checkpoint | 立即采样并保存本地计时点，不启动后台 |
| daemon stop | --yes 确认后收尾运行中的会话并停止后台，不关闭游戏 |
| session programs | 列出实际计时的程序，可选 --game 作品 ID |
| session track | --game、--installation、--if-revision，使用一个或多个 --executable 指定实际程序，或 --reset 恢复跟踪启动程序 |
| session list | installation_id 只在本机能确认实际安装实例时提供，否则为 null。查看最近持久化的会话，可选 --game。运行中时长以最近计时点为准 |
| session update | --id、--if-revision、--seconds，手工修正已结束会话 |
| session remove | --id、--if-revision，--dry-run 预览扣除的秒数，--yes 仅本机移除已结束会话。另加 --propagate 才随下次会话上传同步删除 |
| review show | --game 读取作品级个人记录和当前 revision。rating 为 0 表示未评分 |
| review set | --game、--if-revision，完整替换个人记录。可传 --rating 1 到 10、多个 --tag、短评 --comment 及独立的作品笔记 --note。省略字段清空，全部清除用 --clear |
| route list | --game。默认只返回剧透占位，本机所有者可用 --reveal 展开 |
| route set | --game、--if-revision、--name。提供 --id 时完整替换，可选 --status、--date YYYY-MM-DD、--rating 0 到 10、--note、--snapshot、--spoiler。0 表示未评分，completed 需要 --yes |
| route remove | --game、--id、--if-revision、--yes。保留关联快照 |
| screenshot list | --game。可选 --reveal，返回本机截图的时间、大小、标记、关联的 snapshot 和 snapshot_available。捕获和图片导出在 Windows 桌面执行 |
| screenshot mark | --game、--id、--if-revision。替换 --spoiler 和 --background 两个互斥标记，均不传则清除，不改变快照关联 |
| screenshot link | --game、--id 截图 ID、--if-revision 作品修订、--snapshot 同一作品的快照 ID。save list 的 screenshots 列出关联的非剧透截图 ID |
| screenshot unlink | --game、--id、--if-revision。仅解除关联，保留截图、标记与快照 |
| stats year | --year。可选 --game、--offset-minutes（默认 UTC）、可重复的 --exclude 作品 ID。首次登记前查询全库返回零值和空排行，不创建数据库 |
| stats storage | 可选 --game、可重复的 --exclude，按可见作品和筛选合计列出当前存档逻辑大小、去重大小和截图大小。本机所有者可加 --scan 估算本体大小 |
| stats transfers | --year，可选 --offset-minutes、--remote 和可重复的 --exclude。按同步目标和完成日期查看上下行字节、失败及重试 |
| stats export | 同年度查询，另需 --format json、csv 或 html 和 --output 新文件路径。PNG 长图由桌面导出 |
| privacy hide | --game、--if-revision、--password-stdin。--dry-run 列出绑定，--yes 确认。首次确认设置档案口令 |
| privacy list | --password-stdin。仅本次响应返回隐藏作品、安装实例和逐目标权限 |
| privacy unhide | --game、--if-revision、--password-stdin、--yes |
| privacy allow、privacy deny | 同上，另传 --remote 允许或撤销单个目标 |
| privacy sync | --game、--installation、--if-revision、--remote、--password-stdin。用 --dry-run 预览，核对后用 --yes 传输 |
| rule detect | --installation，先列已确认的选择器，再列引擎规则和常用目录。candidates 含 source、engine、category、confidence、evidence、location 和可供核对的 root。不会绑定候选 |
| rule observe | --installation，采样程序目录内文件的大小与修改时间。再次执行时用 --file 指定首轮 JSON，candidates 列出新增和修改的文件，directories 列出据此推断的目录。可用 matched_save_files 核对[存档置信度](08-save-management.md#如何判断存档置信度)。助手授权必须指定 --root |
| rule show | --installation，返回当前规则、已解析的位置、作品修订和规则修订 |
| rule import | --installation、--file、--if-revision 作品修订，--dry-run 预览实际位置、[兼容版本](08-save-management.md#本机兼容版本) compatible_editions 及下一次新建自动快照时的预计淘汰项 expire_after_next，--yes 确认规则 |
| rule export | --installation，不带 --json 时直接输出[可交换的 JSON 规则](08-save-management.md#规则文件)。无法用变量表示的本机位置返回 NON_PORTABLE_RULE |
| save backup | --installation，可选 --name。--dry-run 按根预览 included、excluded 和总字节数。正式备份内容未变时返回原快照且 unchanged 为 true |
| save list | --installation，按创建时间倒序列出快照。edition_name 标明版本，shared 表示由兼容版本提供，此时 current 恒为 false。sync 按目标列出 remote、remote_id、state（present、expired 或 deleted）和最后确认时间 checked_at，空数组表示没有可见记录。expired 表示目标淘汰，deleted 表示显式删除。受限凭据看不到跨目标汇总字段 remote_deleted |
| save diff | --installation、--id 目标快照，可选 --from 起点快照，默认以当前本地进度为起点 |
| save update | --id、--if-revision 快照修订，以及 --name、--note、--lock 或 --unlock |
| save remove | --id、--if-revision 快照修订。--dry-run 核对 count、size、protected 和 can_propagate。--yes 仅本机移除，另加 --propagate 才随下次快照上传同步删除 |
| save export | --id、--directory，导出到尚不存在的目录，包括 manifest.json 和各根内容 |
| save restore | 仅 Windows。--installation、--id，先用 --dry-run 预览，执行时传入 --plan 和 --yes。Steam 安装实例还需 --allow-steam。source_edition_id 和 snapshot_id 标明来源，执行成功返回接收方的 current_id 与恢复前的 previous_id |
| save recover | 仅 Windows。--installation、--mode resume 或 rollback，先用 --dry-run 取得本次续办或回滚的 plan，再用 --plan 和 --yes 确认 |
| remote add | --name、--url、--yes。--kind 默认 git，另支持 local、smb、webdav、s3 和 sftp。--keep 为每版本自动快照保留数，Git 默认 3，其他默认 10 |
| remote route | 仅所有者，按 --game 或 --collection 预览、修改 Git 和标准存储的作品同步限制。见[按作品限制普通同步](#按作品限制普通同步) |
| remote configure | 仅所有者，--name、--yes，按需指定 --direction、--scope、--trigger、--keep 和[自动同步选项](#按模块和范围同步)。离线时也能修改，未指定项、密钥与版本关联保留。可用 --policy-state 复核 remote list 的 policy_state |
| remote keygen | --out 密钥文件、--recovery 独立恢复文件和 --yes。两个输出都需使用尚不存在的本地绝对路径 |
| remote rekey | --key-file 原密钥或恢复文件、--out 新密钥文件和 --yes。只重新保护数据密钥，保留原文件 |
| remote list | 查看本机目标、仓库身份和本机版本与远端版本的对应关系 |
| remote remove | --name、--yes，仅解除本地关联，保留远端内容与本机快照 |
| sync inspect | --remote 目标名，列出作品 identities、版本 releases、归属 editions、作品时长 playtime、快照和过期记录。两类目标均返回按作品统计的 game_storage、本机 cache_bytes 和 remote_physical_bytes。Git 另列异常标签、可达体积和按版本统计的 scopes，标准存储列出本体批次 |
| sync library-list | 仅所有者，--remote。列出标准存储中可取回资料的作品 game_id、title 和标题冲突标记 conflict |
| sync library | 仅所有者，指定 --remote 以及 --game 或 --collection。按需选 --metadata、--personal、--cover、--screenshots。仅支持标准存储。先 --dry-run，确认时附 --sync-state 和 --yes。单个作品可重复 --choose 字段=版本，分类可重复 --exclude 作品 ID，见[个人游戏库](#个人游戏库) |
| sync clean | 仅所有者，[按版本清理 Git 历史](09-git-storage.md#按版本清理-git-历史)。指定 --remote、--remote-edition，可选本次 --keep。先 --dry-run，确认时附 --sync-state 和 --yes |
| sync status | 仅所有者，可选 --remote，离线列出各目标、作品和版本的时间、存档与身份关联状态 |
| sync check | 仅所有者，--remote，可选 --modules。联网核对已关联版本的待下载数量，仅更新本机状态，不发布或导入数据 |
| sync run | --remote，选择一种[作品范围](#按模块和范围同步)，可选 --modules。--dry-run 预览，--yes 执行，可附 --sync-state。--remote-game 确认作品归属，--remote-edition 单独确认兼容版本 |
| sync import | 仅所有者，--remote、--remote-game 远端作品 ID，--dry-run 预览，--yes 导入作品或恢复已移出的作品，可加 --sync-state 复核预览。目标须允许下载会话。已在库的作品拒绝重复导入 |
| sync merge | 仅所有者，--remote、--source-game、--target-game。以 --dry-run 预览 Git 目标的统计归属，--yes 追加合并记录，返回 event.merge_id |
| sync unmerge | 仅所有者，--remote、--merge-id。以 --dry-run 预览，--yes 追加撤销记录。保留原版存档和本机档案 |
| sync download | --remote、--installation、--id 快照 ID，可选 --remote-edition、--dry-run 或 --yes。取回一份锁定快照，不上传记录或覆盖存档。Git 从独立标签读取 |
| sync progress | 仅 Windows 所有者。--installation、--dry-run 列出本机可用目标，指定 --remote 比较进度。确认时指定同一目标、--id、--sync-state 和 --yes，先保护本机进度再恢复。启动仍需另行确认 |
| sync batch | 一个或多个 --remote，范围和 --modules 同 sync run。使用 --dry-run 或 --yes。每个目标单独合并和发布 |
| sync retry | 使用 --dry-run 或 --yes 按目标合并并重算到期的游戏时间和存档任务。可重复传 --remote 限定目标，省略时跳过手动目标。停用目标始终跳过 |
| sync push-game | --installation、--remote，可选 --remote-edition 和可重复的 --exclude。先用 --dry-run 核对 included、excluded 和 transfer.upload_bytes，再用 --yes 上传本体，可附 --sync-state 复核预览 |
| sync restore-game | Windows 本机所有者，--installation、--remote、--batch，可重复 --exclude 保护额外路径，默认保留本机独有文件，--prune 才移除。先 --dry-run，再用相同参数加 --sync-state 和 --yes 确认 |
| sync pull-game | --remote、--batch、--directory。用 --dry-run 核对数量和大小，--yes 复核并导出到新目录 |
| library scan | --root 指定目录、EXE 或 Windows 快捷方式，可选 --depth 0 至 32（默认 1）、--ignore 文件或目录名（可重复）、--include-tools 显示疑似维护工具、--steam 读取指定 Steam 库。仅所有者可同时加 --all-steam-libraries 扫描清单中的其他本机库 |
| library watch | Windows 指定 --root 目录，可选 --depth、--ignore、--steam。保存该目录的扫描条件并启动持续监听 |
| library watched | 列出目录监听和最近状态。pending 为每个未登记的目录返回一条代表程序路径。后台停止时返回最近一次结果 |
| library unwatch | --id 移除该目录的监听，保留游戏库和实际文件 |
| game add | 必填 --title，可选 --edition 和 --executable，创建作品和版本，可登记已有程序 |
| device list | 本档案的设备列表、可见安装数及 current_id。只读，不采集硬件信息 |
| device create | --name、--yes，新建独立设备身份，返回 id，保留当前选择 |
| device rename | --id、--name、--yes，仅修改名称，不变更设备 ID |
| device select | --from 当前设备 ID、--id 目标设备 ID。--dry-run 核对身份与撤权影响，--yes 复核后切换。切换前请先阅读[换机说明](03-database.md#便携档案换机) |
| game install | --id、--edition、--executable，支持 --if-revision。为已有作品登记安装实例，同名版本复用，新版本与安装实例一起写入，仅记录路径 |
| game relocate | --id、--installation、--executable、--if-revision，以 --dry-run 预览或 --yes 确认。只改路径并保留原实例 ID |
| game uninstall | Windows 本机所有者，--id、--installation、--if-revision，可重复 --exclude 保留文件。先 --dry-run 核对，再以同一参数加 --plan 和 --yes 确认 |
| game unlink | --id、--installation、--if-revision，以 --dry-run 预览或 --yes 确认。仅解绑指定本机安装实例。返回解绑后的版本列表、edition_id 和 installation_id。预览保留当前作品修订 |
| collection list | 按顺序返回分类及可见的 game_ids、count。可用 --game 限定为该作品所属分类及其自身的成员关系 |
| collection create / rename | --name，重命名另传 --id |
| collection add / drop | --id 分类 ID、--game 作品 ID，收藏夹使用 favorites。可传 --if-revision 复核作品修订。成员关系独立于作品修订，重复添加或移除不改变顺序 |
| collection move | --id 移动普通分类，传 --game 时改为移动该分类中的作品。--before 为同级目标 ID，省略则移到末尾 |
| collection remove | --id、--yes，只删除普通分类和成员关系 |
| game developers | 离线列出有效开发商，返回 name、count、game_ids。只统计当前可见作品 |
| game list | 列出有效作品，允许 --status 和 --developer 开发商全名筛选。与 game search 共用 --sort，可取 title、created_at、last_played、play_seconds、released，前缀 - 表示降序，如 --sort=-last_played |
| game search | --query 离线检索原文、标题拼音或首字母，支持按空格分隔的有序标题片段。加 --exact-title 仅匹配完整登记标题、多语标题或逐行别名，保留字符归一化，排除编号、部分匹配、拼音、角色、声优、标签和厂商。完整命中优先，同一等级沿用作品排序。可叠加 --status 和 --developer 筛选 |
| game list / search 组合条件 | --installed yes/no 按本机登记，--source 按已关联站点。--rating-min/max（个人 1–10）、--seconds-min/max（累计秒）、--released-from/to（YYYY、YYYY-MM 或 YYYY-MM-DD）为闭区间，可只给一端，忽略未评分或未知日期。--personal-tag 和 --site-tag 可重复，分别用 --personal-mode 和 --site-mode 指定 all（默认）、any、exclude。不同条件取交集 |
| game show | 以 --id 精确读取 |
| game update | --id 和至少一项 --title、--status，支持 --if-revision 和 --dry-run。预览返回当前作品、修订及有变化字段的 changes |
| game remove | --id，从本档案移出库并解除安装关联。其他设备仍有安装时拒绝移出，--dry-run 预览，--yes 明确确认，支持 --if-revision。保留会话、快照、磁盘文件及远端副本 |
| game launch | Windows、Linux、macOS。--id 与 --dry-run 预览，多实例时指定 --installation。Linux 和 macOS 仅支持 direct；Windows 还支持 Steam 和具名启动方案。预览返回 preset_id、preset_name、preset_review 和 working_directory。确认时传相同的 --installation、--if-revision、--preset、--preset-review 和 --yes |
| preset list | 仅 Windows。--installation，列出方案、默认方案和最近成功使用的方案 |
| preset show | 仅 Windows。--installation、--id，返回完整定义、程序内容哈希、trusted 和 review 指纹 |
| preset import | 仅 Windows。--installation、--if-revision、--file，可用 --replace 指定要替换的方案。导入后处于未信任状态 |
| preset trust | 仅 Windows。--installation、--if-revision、--id、--review 和 --yes。review 必须来自本机当前方案审阅 |
| preset revoke | 仅 Windows。--installation、--if-revision、--id 和 --yes。撤销后清除默认与最近选择 |
| preset default | 仅 Windows。--installation、--if-revision、--id 和 --yes。自定义方案须先信任，使用 direct 恢复直接启动 |
| preset remove | 仅 Windows。--installation、--if-revision、--id 和 --yes |
| bangumi status | 离线查看本档案是否关联、账号编号和允许写回的字段。verified 为 false 表示本次未联网验证 |
| bangumi link | 按[凭据说明](05-metadata.md#关联-bangumi-账号)配置后，用 --yes 联网核对并关联。切换账号前先解除旧关联 |
| bangumi authorize | --user-id 账号数字编号和 --yes。重复 --field 完整设置允许写回的 status、rating、tags、comment，--read-only 撤销全部写回权限 |
| bangumi preview | 只读分页获取游戏收藏。matched 返回按字段比较的 local、remote、direction，unmatched 为待核对条目。保留 plan 用于确认 |
| bangumi apply | --plan 和 --yes，可重复指定 --download 作品UUID:字段 和已授权的 --upload 作品UUID:字段，同一作品的同一字段只能选一次。字段仅限 status、rating、tags、comment。按预览完整替换所选字段，空值会清空原值 |
| bangumi check | 联网检查外部令牌与已关联账号是否相符，失败时保留本机数据 |
| bangumi unlink | --yes 离线删除本档案的关联、写回授权和同步基线，保留已导入内容 |
| metadata search | --source 和 --query，联网查候选，不写入本地档案。Bangumi 可传标题、别名、数字 ID 或作品链接，纯数字标题用 title: 前缀 |
| metadata show | --id，离线查看 external_ids、当前字段 fields 和来源明细 alternatives |
| metadata bind | --id、--source、--external-id，可重复 --also 来源:ID。Bangumi 允许用[作品链接](05-metadata.md#已接入的来源)代替条目 ID，预览与保存均使用数字编号。--dry-run 预览，--yes 与 --if-revision 确认整组关联 |
| metadata order | 仅本机所有者。查看当前档案的来源顺序，可传 --id 预览一部作品。--field 配合 --prefer 调整顺序，--reset 恢复全部默认，只有 --yes 才保存 |
| metadata refresh | --id、--source，用已关联的外部 ID 刷新，预览与确认同 bind。可加 --field 只刷新一个字段。站点未返回该字段时返回 SOURCE_FIELD_MISSING，保留旧值 |
| metadata set | --id、--field、--if-revision，--value 手工锁定或 --unlock 恢复来源优先级 |

运行 `atribox-cli schema show --operation metadata.search --json` 可从 `data.input_schema.properties.source.enum` 读取本机支持的来源。各来源的标识和 ID 格式如下。

| `--source` | `--external-id` |
|---|---|
| `bangumi`、`steam`、`cngal`、`nextmoe`、`ymgal`、`hikarinagi`、`2dfan` | 站内正整数，不带前导零。鲲 Galgame 沿用 `nextmoe`，月幕 Galgame 仅限非商业用途 |
| `vndb` | 作品号，小写 v 加正整数，如 `v27448` |
| `vndb-release` | 发行号，小写 r 加正整数，如 `r42`。`edition` 含平台和条目类型，`references` 可提供作品号和商店编号 |
| `erogamescape` | 批评空间正整数 ID，如 `29089`。搜索和反查通过 NextMoe，仅保存目录标题和批评空间评分 |
| `dlsite` | 大写 VJ 或 RJ 加六位或八位数字，保留前导零，如 `VJ014002` |
| `touchgal` | 由大小写英文字母或数字组成的八位公开 ID，以搜索结果为准 |

[TouchGal](https://developer.touchgal.com/docs/api) 的检索词需 3 至 100 个字符。Windows 优先读取通用凭据 `AtriBox/metadata/touchgal`，用户名可填 `TouchGal`，密码填开发者门户签发的 API 令牌。也可以只为执行资料查询的进程设置 `ATRIBOX_TOUCHGAL_TOKEN`。环境变量可能被子进程继承，请避免设为全局变量。未配置时返回 `SOURCE_TOKEN_REQUIRED`，令牌格式有误返回 `INVALID_CREDENTIAL`，站点拒绝令牌时返回 `SOURCE_UNAUTHORIZED`。

Windows 桌面“设置 → 外部账号”保存的 TouchGal 和 Bangumi 凭据也供同一用户的 CLI 使用。Linux 和 macOS 桌面临时令牌不传给 CLI。Bangumi 可用通用凭据 `AtriBox/metadata/bangumi` 或进程环境变量 `ATRIBOX_BANGUMI_TOKEN`。CLI 不接收明文令牌参数。

同一 Windows 用户可在桌面“设置 → 外部账号”登录后，通过 CLI 使用 `nextmoe`、`erogamescape`（经 NextMoe）和 `hikarinagi` 的授权查询。未登录时仍走公开查询。CLI 不提供浏览器登录或令牌管理命令。VNDB 的作品与发行版查询始终使用公开接口。

检索词和外部 ID 只发送到上表中所选来源对应的服务。同一作品可逐站关联，刷新只读取所选来源已绑定的 ID。站点评分分别位于 alternatives.rating 下，有站点评分时，`ratings` 按站点列出 `source`、原始字符串 `value` 和 `maximum`，未知满分为 `null`。`ratings.steam.source` 为 `metacritic`，表示商店提供的媒体评分。标签逐行存储。字段名包括 name_cn、original、english、aliases、description、developer、released、edition、cover、background、tags、characters、cast、related、rating 和 portraits。VNDB 的 `portraits` 每行以制表符分隔角色名和图片地址。查询不会下载角色图片。

桌面详情面板可点击 `related` 字段中的作品标题，在本地查找完整标题或别名。该入口仅在主动查询时联网预览，不提供关联操作。CLI 仍需显式调用 `metadata search`，再审阅并确认 `metadata bind`。

多站关联示例为 `metadata bind --id <作品ID> --source bangumi --external-id 297264 --also vndb:v27448 --dry-run`。核对 `candidates` 中每个来源的详情和 `merged` 的字段来源。`candidate` 仍是首个指定的条目。`references` 是站点返回的可核对编号，空字符串表示存在多个编号，不会自动加入确认范围。任一指定站点失败时整组不写入，排除该站后需重新预览。

离线预览示例为 `metadata order --id <作品ID> --field developer --prefer steam --prefer vndb --dry-run`。未指定的站点依照该字段的默认顺序排在后面。将 `--dry-run` 改为 `--yes` 后对整个档案生效，其他字段不变。`metadata order --reset --yes` 恢复九个字段的默认顺序。可调整字段为 name_cn、original、english、edition、cover、description、developer、released 和 background。单部作品可通过 `metadata show` 读取 `alternatives` 后，用 `metadata set` 保存并锁定所选值。

Windows 上的资料请求与 HTTPS 同步共用[系统代理](#系统代理)。

通用选项 --data-dir 选择本机档案目录，--json 输出稳定字段。使用作品 ID 处理重名。移出库不会删除游戏和存档。自动化入口与参数见下文。

查找程序目录外的存档时，可由玩家在 Windows 桌面使用“存档规则”右上角的“监控游戏进程”。已有规则时可[重新监控游戏进程并更正位置](08-save-management.md#更正选错的存档位置)。桌面自动监控开关不影响 CLI 启动游戏。CLI 不为存档监控申请管理员权限，`rule observe` 只比较程序目录内的两次采样。

扫描返回 `candidates`、`skipped` 和 `steam_libraries`。普通扫描按程序所在目录分组，Steam 扫描按 `steam_app_id` 分组。`programs` 按评分列出一组程序路径，`executable` 是用于预览的建议程序，优先显示已登记的程序。`installation_id` 表示程序路径已登记，`matching_games` 只列同名作品 ID。Steam 候选另有按 AppID 匹配的 `steam_games`（商店资料或本机登记的作品 ID）和 `steam_installations`（安装实例 ID）。后者非空时保留原绑定，即使程序移动也不要重复登记，应先核对是否需要 `game relocate`。

`game uninstall` 要求独立的安装目录、已确认的存档规则和停止运行的游戏。逐项核对 `directory`、`remove` 与 `protected`。使用相对路径或通配符排除还要保留的文件，变更排除项后需重新预览。确认会移除列出的文件和该安装的关联与配置。不会调用外部卸载程序、移除作品、删除快照或连接远端。请勿用于与其他程序或个人资料混放的目录。

`game unlink` 的 `unlink` 字段列出将随实例移除的启动方案数、跟踪程序数、存档规则修订（0 表示无规则）。Steam 启动关联也会解除。文件、版本、会话、快照和版本级同步队列保留。游戏运行、启动交接、相关会话或自动备份未结束、版本有待恢复操作时，先处理这些操作再解绑。重新登记同名版本可继续查看原快照。

未登记的候选中，`requires_selection` 为真时请用户从 `programs` 指定程序，不能直接采用预览路径。为假时可沿用预选，也可改选。`auxiliary` 标记当前预览的疑似维护工具。默认隐藏这类工具，`skip_reasons` 按跳过路径标记 `no_valid_program`（没有可用程序）。可加 `--include-tools` 复查。

核对标题、版本和可选的 `steam_app_id` 后，用 `game add` 新建或 `game install` 关联，将选中的路径传给 `--executable`。扫描本身不写库、不联网。档案所有者可单独指定程序或快捷方式提取建议标题，Windows 会参考程序版本资源。受限助手只能扫描授权范围内的目录。桌面添加时的自动检索不改变 CLI 的必填参数。

`game add` 默认创建 `unplayed` 作品。确认启动并创建本机进程后，作品自动转为 `playing`，已标记为 `completed` 的作品保持原状。状态变化会递增作品修订，`game launch` 返回更新后的 `revision`。Windows 通过 Steam 启动时，由后台在观察到实际进程后更新状态。命令行不请求管理员权限。若 Windows 拒绝启动游戏并返回 `PROCESS_START_FAILED` 和退出码 5，可由玩家在桌面端核对路径后选择管理员重试。

game add 和 game install 登记本机程序时可指定 --steam-app-id。本机所有者登记标准 Steam 安装时自动读取[历史时长](07-playtime.md#steam-历史时长)。手选程序能唯一匹配安装清单时也可读取，保留原有启动方式。Windows 确认后通过 Steam 请求启动，预览返回 steam_app_id。此时 pid 为空，请求送达不代表游戏进程已经出现。Linux 和 macOS 对这种安装实例返回 `STEAM_LAUNCH_UNSUPPORTED`。仅绑定 VNDB 发行版或 Steam 商店资料不会改变启动方式。

对于 `steamapps/common` 下的 Steam 安装，登记、重新定位和 Windows 启动均检查清单。`STEAM_APP_UNAVAILABLE` 表示程序或清单缺失、无效或未安装，请在 Steam 客户端安装或验证游戏。`STEAM_APP_MISMATCH` 表示清单指向其他目录，请核对后重新定位。系统无法移交请求时返回 `STEAM_LAUNCH_FAILED`，修复客户端后可重试。

启动预览返回 id、revision、edition、installation_id、executable、working_directory、preset_id、preset_name、preset_review、dry_run 和空 pid。确认时原样传回安装实例、作品修订、方案 ID 与审阅标记。Linux 和 macOS 的 direct 方案 ID 为 `direct`，审阅标记绑定本机可执行文件内容，这两平台不执行具名方案。方案或关联程序在预览后变化会返回 `PRESET_CHANGED`。Windows 未信任方案返回 `PRESET_UNTRUSTED`，缺少转区程序或辅助程序分别返回 `LOCALE_TOOL_NOT_FOUND` 或 `ACTION_NOT_FOUND`。成功时 pid 仅表示系统已创建进程。未选定唯一实例返回 `AMBIGUOUS_INSTALLATION`，缺少确认信息返回 `CONFIRMATION_REQUIRED`，修订已变化返回 `REVISION_CONFLICT`。助手执行启动还须通过[独立审批或预授权](15-agent.md)。

启动方案只能由本机所有者管理。导入不会执行动作。审阅会显示程序路径、参数、环境变量和可执行文件内容哈希。环境变量存于本机 SQLite 且未加密，请勿保存凭据。只有本机所有者明确审阅并使用 `preset trust --yes` 后，方案才能启动。撤销或移除当前默认方案会恢复 `direct` 并清空最近选择。数据库恢复会清除方案信任。

自定义参数按独立值传递。转区程序的参数排在游戏 EXE 路径和方案参数之前，工作目录留空时使用游戏程序目录。Steam 安装实例不支持自定义参数、工作目录、环境、转区工具或辅助动作。退出动作或需要随游戏退出清理辅助进程的方案要求后台可用，后台无法启动时会在运行游戏前返回 `WORKER_REQUIRED`。后台异常退出后不能保证退出动作和辅助进程清理。启动后或退出阶段发生 `abort` 时只停止后续动作，已经启动的游戏不会被回滚关闭。

按 last_played 或 play_seconds 排序的列表另附这两个字段，没有本地会话时 last_played 为 null，play_seconds 仍可包含 Steam 历史。

启动预览的 `run_state` 为 `idle`、`starting` 或 `running`。发出启动请求后返回 `starting`。重复启动返回 `GAME_STARTING` 或 `GAME_RUNNING`，并发操作也可能返回 `SAVE_BUSY`。Linux 和 macOS 按本机用户、程序路径、PID 和创建时刻检查直接启动的进程。CLI 和 MCP 不切换窗口。

Windows 确认启动时按需启动当前档案的计时后台。monitoring 表示后台是否可用，Windows 后台不可用时仍可离线启动。临时后台默认等待实际游戏进程出现，首次等待约 60 秒，最后一个游戏进程退出后延迟约 5 秒退出。需要从资源管理器或 Steam 独立启动时可先执行 daemon start 保持监听。Linux 和 macOS 目前返回 `monitoring=false`，启动不会自动创建会话或计时。

## 个人游戏库

使用独立的非 Git 目标。资料同步只在本机所有者明确选择时运行，沿用目标的上传与下载方向。普通同步、批量重试和 MCP 都不会传输这些字段。请先核对目标的加密范围，单独加密会话或存档时，个人资料仍是明文。

- `--metadata` 包含标题、游玩状态、版本名、已确认的外部 ID、各来源的资料原值和手工锁定状态。新档案指定原作品 UUID 并选择此项即可登记作品，无需安装程序。已移除、隐藏或身份冲突的作品不会自动恢复或改绑。
- `--personal` 包含个人评分、作品笔记和个人标签。未选内容及其合并基线保持原样。传输不含安装实例、启动方案或数据库。本机文件路径不要写入手工字段或笔记。
- `--cover` 单独交换档案内的 PNG 封面，最大 16 MiB，宽高均不超过 4096 像素。保留 PNG 原始字节，图片可能带有附加信息。裁剪和桌面偏好留在本机。本机封面缺失时可取回远端副本，不发布删除。封面沿用 library 加密范围。
- `--screenshots` 单独传输所选作品的 PNG 原图、截图 UUID、时间、快照 ID 与剧透标记，包含剧透图片和 PNG 附加信息。每张不超过 128 MiB 和 6400 万像素。使用 `library` 或 `all` 可加密。背景选择仅保存在本机。冲突按 `screenshot.<截图 UUID>` 核对。重复取回不会新增相同 ID。缺失的本机图片可以从目标补回，已有不同内容的路径不会被覆盖。截图可先于存档下载，关联 ID 在同一作品取回对应快照后才可定位。

在另一台设备上先用 `sync library-list --remote home` 查找原作品 ID，再按同一 ID 执行相同步骤。预览的 upload 列出要发布的字段，download 列出本次要写入本机的值。conflicts 按字段列出 local 和远端事件 ID 对应的可选值。未选择时保留双方，允许上传时另存本机分支。选择后须用相同参数重新预览再确认。

```powershell
$scope = @('sync', 'library', '--remote', 'home', '--game', $game, '--metadata', '--personal')
$plan = & $cli @scope --dry-run --json | ConvertFrom-Json
$plan.data
# 确认变更后执行
& $cli @scope --sync-state $plan.data.sync_state --yes
# 若 note 有冲突且决定保留本机内容
$plan = & $cli @scope --choose note=local --dry-run --json | ConvertFrom-Json
$plan.data
& $cli @scope --choose note=local --sync-state $plan.data.sync_state --yes
```

按本机分类选择时，把 `--game $game` 换成 `--collection $collection`，收藏夹使用 `favorites`。可加多个 `--exclude $game` 排除作品。分类名和成员关系不上传。预览的 items 只列允许同步的作品和字段名。隐藏、已移除及排除的作品不参与。成员、作品或目标发生变化后重新预览。有冲突时单独用 --game 查看及选择版本。

确认时逐作品提交，已成功的作品不会因后续失败回滚。部分成功返回 PARTIAL_SUCCESS（退出码 12），全部失败返回 BATCH_FAILED（首个错误退出码）。从 `error.details.failed` 和 `error.details.items` 查看失败数与逐项结果。成功项带 ok 和 revision，失败项带 ok 和 error。排除已完成作品后重新预览即可重试。

## 按模块和范围同步

Git 和标准存储使用同一组命令。目标 `--scope` 限定可传输的数据，单次 `--modules sessions` 只传游戏时间，`--modules saves` 只传游戏存档，`--modules both` 取两者与有效授权的交集。省略模块时按目标和作品设置执行。每次指定一个范围。

| 范围 | 选择方式 |
|---|---|
| 全部作品 | `--selection all`。允许下载时间时，接收远端新作品、版本和会话，空档案也能使用 |
| 一个或多个作品 | 重复 `--game <本机作品 ID>`，包含选中作品的版本 |
| 分类 | `--collection favorites` 或 `--collection <分类 ID>`，使用本次可见成员 |
| 版本 | `--edition <本机版本 ID>`，无需安装实例 |
| 安装实例 | `--installation <本机安装实例 ID>`，只处理对应版本 |
| 未同步 | `--selection unlinked`，选择当前目标下尚无成功记录的版本及模块 |
| 已修改 | `--selection changed`，使用已关联版本的本机变更索引，远端新增内容应另用全库同步检查 |

```powershell
$time = @("sync", "run", "--remote", "github", "--modules", "sessions", "--selection", "all")
$preview = & $cli @time --dry-run --json | ConvertFrom-Json
$preview.data.items
& $cli @time --sync-state $preview.data.sync_state --yes --json
& $cli sync run --remote github --modules saves --edition $edition --dry-run --json
& $cli sync batch --remote github --remote home --modules sessions --collection favorites --dry-run --json
& $cli sync check --remote github --modules sessions --json
& $cli sync status --remote github --json
```

作品和版本身份是两个模块的共同依赖。只传时间时无需安装游戏、存档规则或存档密钥，不扫描存档、不创建或淘汰快照，也不下载存档对象。仍核对目标、授权和会话加密设置。仅同步存档时交换已有快照及相应删除标记，不上传会话。隐私作品走独立授权入口。首次接收的陌生作品只登记身份、版本和时间，存档按版本另行选择。

对 Git 和标准存储，`sync run --modules sessions --selection all` 接收游戏时间或 `sync import` 单独导入时，`identity_match=restore` 表示恢复已移出游戏库的作品。即使没有新会话，也会按原绑定或一致的 UUID 恢复本机作品、补全版本和来源并合并会话。保留本机标题与历史，不重新登记程序或下载存档。开启启动时接收游戏时间后也会按作品授权恢复。仅上传、仅存档、检查、预览和后台变更队列不会恢复作品。身份冲突需先核对。

所有者预览接收游戏时间或 `sync import` 时，可选字段 `metadata_sources` 列出远端身份所含的资料来源标识。普通同步预览含来源时，另有布尔字段 `metadata_ready`。它为真表示条目 ID 已匹配且无需补全资料或下载封面。该判断纳入 `sync_state`，复核时发生变化需重新预览。确认后会在本机为缺失的资料或封面排队。由桌面应用[按原条目 ID 联网补全](05-metadata.md#接收同步作品后补全资料)，CLI 不等待资料站响应。Git 和标准存储的普通同步均不传输封面文件。

预览时看 `items` 中的 `game_id`、`edition_id`、`remote_game`、`remote_edition`、`identity_match`、`direction`、`scope` 和 `range`。已有绑定、UUID 与外部 ID 须一致。相似标题只列入 `candidates`。遇到 `conflicts`，先选单个作品或版本，再用 `--remote-game <远端作品 ID>` 或 `--remote-game new` 重新预览。仅在确认存档兼容后，对指定版本或安装实例使用 `--remote-edition <远端版本 ID>`。批量请求跳过身份冲突的作品并继续其余作品。执行时部分成功返回 `PARTIAL_SUCCESS` 和退出码 12，全部失败返回 `BATCH_FAILED` 和首个错误退出码。逐项结果见 `error.details.items`。

`sync status` 的 `sessions` 和 `saves` 分别返回 `state`、`last_sync`（Unix 秒）、`error`、`upload`、`download` 与 `automatic`。上传数按本机待办的记录 ID 去重，精确传输量以预览为准。下载数取上次检查结果，`null` 表示尚未核对。`sync check` 不覆盖待上传任务。未检查的模块不推断远端是否有更新。目标或作品策略停用、待确认身份、分叉和失败分别显示为 `disabled`、`identity_conflict`、`fork` 和 `failed`。

`sync status` 各模块和 `remote list` 的 `last_transfer`、`pending` 还会按错误码提供 [Git 排查提示](16-error-recovery.md#git-同步错误)，没有对应提示时 `error_message` 为空。程序应根据 `error` 判断原因。

Windows 下 `--trigger changes` 启用按事件同步。下表的模块选项可用于 `remote add` 和 `remote configure`，均可选 `off`、`sessions`、`saves` 或 `both`。目标和作品限制仍然生效。

| 选项 | 默认 | 行为 |
|---|---|---|
| `--on-change` | both | 会话结束、修改及传播删除仅排时间任务。创建、锁定快照及传播删除仅排存档任务 |
| `--on-game-exit` | off | 会话结束时额外排队所选模块。只想在游戏退出时同步时间可将 on-change 设为 off |
| `--on-startup` | off | 桌面启动时下载时间或检查待下载快照，不上传或应用存档 |
| `--on-shutdown` | off | 桌面退出时由常驻后台同步已关联版本 |
| `--on-interval` | off | 定时同步已关联版本。`--interval-minutes` 取 1 至 10080，默认 60 分钟 |

```powershell
& $cli remote configure --name github --trigger changes --on-change sessions --on-startup sessions --yes
& $cli daemon start
```

## 按作品限制普通同步

先用 `remote route --name home --collection favorites --scope saves --trigger manual --dry-run` 离线预览。核对 `items` 的作品 ID、标题、作品设置 `before` 和 `after`，以及与目标策略取交集后的 `effective_before` 和 `effective_after`。将 `--dry-run` 换成 `--route-state <route_state> --yes` 确认。目标、设置或选中作品清单变化会返回 `PLAN_CHANGED`，整个批次不写入。

- `--game` 可重复，或用 `--collection` 指定收藏夹或本机分类 ID。重复作品只列一次。隐藏、移出库及本次 `--exclude` 指定的作品跳过，保留原策略。成员后来增删不会自动改写作品设置。
- 省略的设置保持原值。只查看可传 `--game <作品ID> --dry-run`。方向 `--direction` 支持 both、upload、download、disabled。范围 `--scope` 支持 both、sessions、saves。触发方式 `--trigger` 支持 inherit 和 manual。用 `--direction both --scope both --trigger inherit` 恢复跟随目标。
- 作品设置只能限制目标已允许的范围。方向或类型没有交集时按停用处理。任一方设为 manual 时需指名目标。修改作品限制后，该目标下此作品的已有待办转为手动。
- 作用于关联本机作品的会话和存档，包括单份取回、启动前检查、重试和跨目标转发。不会主动传输，也不改写已传内容。新建作品导入、整库检查、本体与个人资料使用各自的显式操作和目标策略。Git 和标准存储共用此设置。

## 系统代理

在 Windows 上，检索资料、下载封面和通过 Git HTTPS、WebDAV、S3 同步时，依次使用 `HTTPS_PROXY`、`ALL_PROXY` 和当前用户的系统代理设置。`NO_PROXY` 可指定直连站点。Windows 按站点处理系统例外和自动配置，返回多个代理时使用首选项。传给自动配置脚本的地址只含协议、主机和端口。

每次打开同步目标时重新选择代理。预览、手动同步、后台任务和重试都遵循此规则。修改系统代理后可直接重新预览。环境变量取自运行中的进程，修改后需要重新启动相应客户端或后台进程。

Git 仍遵循单独配置的 `http.proxy` 和站点代理。SSH、SFTP、本地目录及 SMB 保留原有连接方式。遇到 HTTP 407 时先检查代理登录，参见[存档与同步排查](16-error-recovery.md#存档与同步)。

## 标准存储与密钥

`git` 使用独立私人仓库。GitHub HTTPS 优先使用 [GitHub CLI 登录](09-git-storage.md)，其他 Git 目标使用系统 Git 凭据。默认不加密。添加时可用 `--encrypt sessions,saves --key-file <本机密钥文件>` [加密会话与存档](09-git-storage.md#加密会话与存档)，也可只指定 sessions 或 saves。此时 `--credential` 只选择解锁密码。作品身份仍可读。密钥生成、保管及换密方法与标准存储相同。

下表适用于其余五种目标。每个目标需要专属的空目录、空前缀或已有的 ATRIBOX 数据集。请先在一台设备上初始化，再连接其他设备。

| --kind | --url 与认证 |
|---|---|
| local | 已存在的本地目录绝对路径 |
| smb | 系统已挂载的共享目录或 Windows UNC 路径，沿用系统登录 |
| webdav | HTTPS 目录地址，使用用户名和密码。服务需支持 Depth 1 的 PROPFIND、GET 和 PUT |
| s3 | `https://主机/桶/前缀/`，使用访问密钥 ID 和密钥，通过 SigV4 签名。--region 默认 us-east-1。需要 ListObjectsV2、GetObject 和 PutObject |
| sftp | `sftp://主机/目录/`，使用用户名和密码。--host-key 必填，传入通过可信渠道核实的 SHA256 主机指纹的 Base64 部分 |

网络地址使用 ASCII 路径，不含账号、密码、查询参数和片段。不跟随重定向。服务登录从进程环境变量 `ATRIBOX_USER` 和 `ATRIBOX_SECRET` 读取。可用 `ATRIBOX_CA_FILE` 指定 HTTPS 信任的 CA 文件。为不同目标配置不同的 `--credential` 名称。例如使用 `--credential NAS` 时读取 `ATRIBOX_NAS_USER`、`ATRIBOX_NAS_SECRET`、`ATRIBOX_NAS_CA_FILE` 和 `ATRIBOX_NAS_PASSWORD`。Windows 优先读取用户的通用凭据 `AtriBox/NAS`，解锁密钥使用 `AtriBox/NAS/key` 的密码。数据库仅保存凭据引用及本机密钥文件路径。

- `--direction` 取 both、upload、download 或 disabled。常规同步的 `--scope` 取 both、sessions 或 saves。默认双向，传输已结束会话和快照。上传仍要读取目标清单以检查冲突。常规同步必须选择目标和范围。
- `--trigger` 默认 normal，仅在用户发起普通同步或重试时传输。设为 manual 后只在明确选择目标时同步，重试须指定 `--remote`。手动模式不改变传输方向或范围。disabled 停止访问，保留队列。调低保留数在下次允许上传存档时生效。
- `sync run` 和 `sync download` 可在确认时传 `--sync-state` 复核预览。普通同步包含[授权转发](10-sync-protocol.md#跨目标转发)，来源下载权限变化后请重新预览。每个版本的 direction、scope 为本次有效授权。range.sessions 列出参与的远端版本，deleted_upload 和 deleted_download 分别是上传、下载会话修订中包含的删除数，range.saves 限于选定版本。upload 统计待发布记录（含锁定更新），download 统计待合并的新会话或修订及新增快照，expire 为本目标本次淘汰数。有显式删除待发布时，range.saves.delete 单独统计数量。archive.deleted 按快照 ID 列出删除标记。下载快照不覆盖当前存档。
- `--limit-kib` 设置每秒 KiB，默认 0 不限速。本地和共享目录按对象大小等待，网络使用 libcurl 限速。
- `--encrypt` 默认 none，支持 all、sessions、saves、sessions,saves（会话与存档）、game 和 files（存档与本体）。标准存储可单独指定 library 或与 sessions、saves、sessions,saves、game、files 之一组合，如 `--encrypt sessions,library`。all 包含个人资料。启用时必须指定 `--key-file`。标准存储初始化、完整检查及访问加密模块需使用一致的加密范围和数据密钥。已有目标的明文时间模块可以独立访问。新目标建议单独生成密钥。
- 创建密钥时从 `ATRIBOX_PASSWORD` 读取密码。将生成的密码保护文件和恢复文件分开存放在限制访问的本地目录。恢复文件单独即可解锁，请离线保管，不要放在游戏、存档或同步目录中。换机可用恢复文件和 `ATRIBOX_NEW_PASSWORD` 执行 `remote rekey`，再用新文件添加目标。若从原密码保护文件换密，另需通过 `ATRIBOX_PASSWORD` 提供原密码。换密不会撤销旧文件或丢失的副本。全部解锁材料丢失时无法恢复。

以下 PowerShell 示例假设已经设置了进程环境中的密钥密码，目录已创建，`$instance` 是本机安装实例 ID。

```powershell
$cli = '.\atribox-cli.exe'
& $cli remote keygen --out D:\Keys\home.key --recovery E:\Offline\home.recovery --yes
& $cli remote add --kind local --name home --url D:\Backups\ATRIBOX --encrypt all --key-file D:\Keys\home.key --yes
& $cli sync inspect --remote home --json
$plan = & $cli sync run --remote home --installation $instance --dry-run --json | ConvertFrom-Json
$plan.data.range
& $cli sync run --remote home --installation $instance --sync-state $plan.data.sync_state --yes --json
```

本体按安装程序所在目录采集，需先确认存档规则。跳过规则中的整棵存档根、点号开头的名称、常见存档、设置和截图目录等。额外排除项匹配相对路径或名称，支持 `*` 和 `?`。自动识别无法覆盖所有私有文件，请务必核对预览。程序不经 Git 传输本体，也不会自动执行下载文件。上传返回的 batch 或检查结果 games 中的 batch 可用于导出。

原地恢复仅使用该目标上已与安装实例关联的作品和版本。批次需包含本机登记的程序。执行前请退出游戏，逐项核对 `directory`、`add`、`replace`、`remove` 和 `protected`。排除项和存档根同时保护本机文件与远端同名路径。默认保留本机独有文件，只有指定 `--prune` 时才移除预览列出的额外文件。`staging_bytes` 是待写入的新文件总长度，另需为目标缓存预留空间。变更选项后重新预览。下载文件不会自动执行。

```powershell
$restore = @("sync", "restore-game", "--remote", "home", "--installation", $installation, "--batch", $batch, "--exclude", "my-options.xml")
$review = & $cli @restore --dry-run --json | ConvertFrom-Json
$review.data | ConvertTo-Json -Depth 8
# 核对文件清单并决定恢复后再执行下一行
& $cli @restore --sync-state $review.data.sync_state --yes --json
```

预览的 included 列出待传文件相对路径，excluded 按相对路径标记排除原因。save_root 表示已确认的存档范围，private 表示内置过滤，pattern 表示附加排除规则。跳过整个目录时只列目录本身。size 为所选文件的原始总字节数。transfer.upload_bytes 为去重、压缩和可选加密后仍需上传的块字节数，不含清单、回读与网络开销。

确认时可传 `--sync-state <上次预览的 sync_state>`。目标批次、关联或待传文件的路径、大小、修改时间等发生变化时返回 PLAN_CHANGED，请重新预览。桌面上传自动复核。该复核不比较修改时间和大小均未改变的文件内容，传输仍会独立计算内容摘要。

`sync inspect` 的 `game_storage` 以合并归属后的远端作品 ID 为键。`logical_bytes`、`unique_bytes` 分别为保留存档的逻辑大小和去重对象大小。Git 的 `reachable_bytes` 按作品对各版本的根取并集。标准存储另列 `save_chunk_bytes`，以及全部本体批次的 `game_bytes`、`game_unique_bytes`、`game_chunk_bytes`（逻辑、整件去重、分块去重）。分块按对象 ID 去重，计明文长度。目标总量读取顶层字段，缓存为该目标本地缓存目录内的文件大小。远端物理占用无法确定时返回 null。

普通同步遇到可重试错误时记入目标队列。首次等待 5 秒，此后加倍，最长 1 小时。`remote list` 的 pending 列出本机作品 game_id、版本 edition_id、模块 module、失败次数 attempts、错误码 error、到期时间 retry_after（Unix 秒）和后台执行资格 automatic。attempts 为 0 表示刚排队，尚无失败。last_transfer 为最近一次可见传输的结果，没有记录时为 null。到期后可运行 `sync retry --yes`。单次取回和本体传输请重新执行原命令。批次部分失败返回 12，逐项目标结果在 error.details.items 中。transfer 计数按内容块统计，字节数不包含目录枚举、回读校验和协议开销。

Windows 下，可用 `remote configure --name home --trigger retry --yes` 允许常驻后台重试已绑定版本的后续普通同步故障。此模式只处理已经尝试过的同步。

用 `remote configure --name home --trigger changes --yes` 还可为已绑定版本自动排队。目标必须允许上传相应数据。本机会话结束或修正时长、新建快照、首次锁定或明确选择传播删除时排队，约三秒后可传输。快照内容未变、改名、备注、仅本机删除和助手直接写入都不触发排队。连续变更保留原退避时间，传输期间的新变更留到下一轮。每次按目标当前范围执行普通同步，双向目标也会下载。

两种模式均由 Windows 常驻后台执行，可用 `daemon start` 开启。已配置的桌面启动或退出事件也会请求启动常驻后台。`daemon start` 和 `daemon stop --yes` 只控制当前后台，不改动桌面设置中的登录恢复选项。`daemon stop --yes` 停止接收新任务，已开始的单次传输可能继续到结束。随游戏启动的临时后台只记录待办。同一目标的到期项合并执行，不同目标依次处理，长传输可能延后其他目标。检测到网络恢复会提前重试自动任务。重试按最新本机记录与目标批次重新计算范围。明确指定远端作品、私密同步、助手审批及未绑定版本不在自动重试范围内。切回 `--trigger normal` 可关闭。队列遇到不可重试错误或授权变更后需核对原因，手动同步成功后后续变更才会自动传输。

`version` 的 `database_schema_version` 和 `doctor run`、`database restore` 的 `data.schema_version` 都表示程序支持的数据库格式版本，当前为 1。响应外层的 `schema_version` 表示 CLI JSON 协议版本。开库和恢复同时核对格式版本和完整结构摘要，任一不符时返回 `UNSUPPORTED_SCHEMA` 并保留原件。详见[开发期数据库](03-database.md#开发期数据库)。

## 输出约定

成功包含 schema_version、ok、data。列表 meta 返回 count 和 next_cursor。错误包含 error.code、exit_code、message、retryable 及可选 details。字段使用 snake_case，枚举用英文。记录时间为 UTC ISO 8601，授权、计划与退避期限为 Unix 秒，时长为秒，容量为字节。错误码与语言无关。

| 退出码 | 语义 | 退出码 | 语义 |
|---|---|---|---|
| 0 | 成功 | 8 | 网络错误 |
| 1 | 一般错误 | 9 | 存储错误 |
| 2 | 参数错误 | 10 | 游戏运行中 |
| 3 | 未找到 | 11 | 数据校验失败 |
| 4 | 匹配歧义 | 12 | 部分成功 |
| 5 | 权限不足 | 13 | 资源忙 |
| 6 | 需要确认 | 14 | 取消 |
| 7 | 版本或数据冲突 | 15 | 超时 |

## 自动化入口

| 命令 | 用途 |
|---|---|
| schema list / schema show --operation game.update | 查询当前身份可用的操作定义或单项输入输出 Schema |
| mcp serve | 启动 [本地 MCP](14-mcp.md)，只使用标准管道 |
| agent grant / grants / revoke | 所有者签发、查看或撤销授权 |
| agent plans / approve / deny | 所有者核对、批准或拒绝计划 |
| agent audit / undo | 查看脱敏审计，所有者按审计 ID 撤销可逆修改 |
| batch run --stdin | 每行一个 JSON 请求，按输入顺序处理 |
| task list / get / pause / resume / cancel / retry | 列出任务或用 --id 选择一项。get 可配 --wait 和 --timeout 秒 |
| events list / subscribe | 可用 --after 指定上次序号，--kind 指定事件。订阅以 JSONL 输出，--timeout 秒限制订阅时间 |
| doctor run | 只读检查档案、安装实例和存档。--remote 检查指定目标的清单和 Git 标签，--full 复核实际内容。见[诊断与修复预览](16-error-recovery.md#诊断) |

`--profile` 是 `--data-dir` 的别名，值为档案目录。`--json` 返回完整信封。`--jsonl` 对列表逐行输出对象，对批次逐行输出完整结果。`--quiet` 省略普通成功输出，`--verbose` 将请求 ID 写到标准错误。所有命令均可非交互调用，接受 `--non-interactive`。缺少确认时直接报错。

列表先按授权过滤，再用 `--filter status=playing` 精确筛选，用 `--sort title` 升序或 `--sort=-revision` 降序排序。`--limit` 为 1 至 10000 项。下一页传 `--cursor` 和上次 JSON 结果的 `meta.next_cursor`，保持查询条件不变。游标是结果偏移，翻页期间应避免改动库。用 `--fields id,title,status` 选择查询结果的顶层字段。列表不指定条数时返回全部匹配项，事件另有单页限制。

`game list` 和 `game search` 支持选择 id、title、status、revision、created_at、updated_at、editions、last_played 和 play_seconds。查询或筛选游玩时长、最近游玩时间无需改变排序。没有会话和导入时长时分别返回 0 和 null。未知投影字段、无效精确筛选、未知排序和越界游标分别返回 `INVALID_FIELD`、`INVALID_FILTER`、`INVALID_SORT` 和 `INVALID_CURSOR`，退出码均为 2，需修正请求后再提交。空结果也会校验字段。

### 批处理

以下 PowerShell 7 示例在独立临时档案运行。标准输入为 UTF-8。操作名、参数类型和必填项见 `schema show`。参数名使用下划线，重复选项传数组。

```powershell
$cli = '.\atribox-cli.exe'
$demo = Join-Path $env:TEMP ('atribox-' + [guid]::NewGuid())
@(
  '{"operation":"game.add","arguments":{"title":"夏日"},"idempotency_key":"demo-1"}'
  '{"operation":"game.add","arguments":{"title":"冬夜"},"idempotency_key":"demo-2"}'
) | & $cli --data-dir $demo batch run --stdin --jsonl
& $cli --data-dir $demo game list --fields id,title,revision --limit 1 --json
```

批量修改状态前先执行 `batch run --stdin --dry-run --jsonl`。每行使用 `game.update`，在 arguments 传 id、if_revision 和 status。预览返回 `data.changes.status.before` 和 `after`，无变化时 changes 为空对象。整批预览强制各行使用 dry_run，不支持预览的行报错，不可同时指定 --async。核对后使用同一批输入移除命令行的 --dry-run 提交。每行按自己的修订和授权执行，失败不会回滚已成功项。

`request_id` 用于追踪，`idempotency_key` 用于防重。game.update 对有效作品 UUID 另返回 object_id 和 retryable。同步批次也可在命令行传 `--idempotency-key` 为未指定键的行按位置派生键，重试时应保持原顺序。部分失败退出 12，JSON 模式查看 `error.details.items`。只重试失败项时使用各行原有的键。若修订冲突，先重读并核对差异，修改参数后使用新键。授权管理不接受批量输入。

使用 `--async` 把支持的单项操作或整批交给独立后台进程。以提交结果的 `data.id` 查询进度。助手需 task.get 权限。审批、任务、事件与重试约束详见 [Agent 使用说明](15-agent.md)。

## 数据库备份与恢复

仅本机所有者可执行 database 命令。它们不接受批量、异步、幂等键或助手授权。备份含隐私数据，按原档案的访问级别保护。恢复先选备份 ID 和尚不存在的本地目录，核对后将 `--dry-run` 改为 `--yes`。

```powershell
atribox-cli --data-dir $profileDir database backup --json
atribox-cli --data-dir $profileDir database list --json
atribox-cli --data-dir $profileDir database restore --id $backupId --output $newDir --dry-run --json
atribox-cli --data-dir $profileDir database restore --id $backupId --output $newDir --yes --json
atribox-cli --data-dir $newDir doctor run --full --json
```

手动副本永久保留。更新程序前使用 `database backup --before-upgrade` 单独轮换。列表按创建时间倒序，`created_ms` 为 Unix 毫秒。摘要不匹配返回 `DAMAGED_BACKUP`，目标已存在返回 `DESTINATION_UNAVAILABLE`。恢复结果中的 `missing_assets` 是未能补回的快照对象和截图数，参见[恢复范围](16-error-recovery.md)。

## 路线、年度报告和隐私

路线、截图标记和隐私变更使用作品修订，写入后请重新读取 revision。路线状态为 unplayed、playing、completed、paused 或 dropped，不自动改写作品状态。仅本机可管理隐私和展开剧透。privacy 命令从标准输入读取一行 UTF-8 口令，不支持批量、后台或幂等回执。避免在命令行或历史记录中写入口令。

```powershell
atribox-cli route list --game <作品ID> --json
atribox-cli stats year --year 2026 --offset-minutes 480 --exclude <作品ID> --json
atribox-cli stats export --year 2026 --offset-minutes 480 --format html --output report.html
```

JSON 包含日、周、月、设备、标签、厂商和排行等明细。HTML 为独立网页，CSV 为作品排行。通关率按年内有有效时长的作品计算，取当前作品状态。设备及存储统计不展示本机路径。

桌面「设置 → 存储管理」与 `stats storage` 共用当前可见范围。各作品的 `games` 明细单独按存档摘要去重，合计在筛选范围内重新去重。选择扫描安装目录时，`game_bytes` 采用本体上传的默认文件范围，排除已配置的存档根和常见个人设置，无存档规则时只能按默认文件名排除。未扫描、目录不可读或无法独立归属时为 null。当前未安装的作品在扫描后计零。查询不会联系同步目标。

桌面「同步中心 → 同步记录」和 `stats transfers --year 2026 --offset-minutes 480` 都按完成时间归入指定 UTC 偏移下的当地日期。顶层为合计，`targets` 以目标名为键，各目标的 `days` 按日期汇总。只计本机确认执行的同步操作，含本体、个人资料和失败操作。只读检查、诊断和预览不写历史。会读取多个作品清单的操作只记一次。若涉及隐藏、移除或显式排除的作品，整次不展示。

- `operations` 统计操作次数，`failures` 含部分失败，`retries` 统计再次执行待重试的普通同步和 Git 引用冲突自动重试。
- `uploaded_bytes`、`downloaded_bytes` 计标准存储实际读写的字节，含清单、重复校验、回读、失败前传输和网络请求响应体，排除本地缓存命中、网络头部与协议开销。本机目录和 SMB 按文件读写计量。
- 系统 Git 或未取得字节计数的操作计入 `unmeasured`。含这类操作时总字节为 null，`measured_upload_bytes` 和 `measured_download_bytes` 仍提供可测部分。统计在操作退出前写入，强制结束进程可能缺记录。若同步成功但历史写入失败，响应带 `traffic_recorded=false`。
