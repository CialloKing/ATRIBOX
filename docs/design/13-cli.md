# 13 命令行协议

命令名为 atribox-cli，按领域和动作分层。标准输出只放结果，诊断与进度走标准错误。机器输出 UTF-8，无颜色。JSON 模式每次一个结果，JSONL 每行一个对象。没有交互终端时不得悬停等待输入。

## 已交付命令

| 命令 | 参数与行为 |
|---|---|
| version | 返回应用版本和结构版本，不创建数据库 |
| agent capabilities | 枚举已交付的业务操作，不声称后续模块可用 |
| daemon start | Windows 当前用户后台，按档案单实例，持续监听已登记的计时程序 |
| daemon status | 返回 running、pid、active 和 persistent。后台未运行时不会自动启动 |
| daemon checkpoint | 立即采样并保存本地计时点，不启动后台 |
| daemon stop | --yes 确认后收尾运行中的会话并停止后台，不关闭游戏 |
| session programs | 列出实际计时的程序，可选 --game 作品 ID |
| session track | --game、--installation、--if-revision，使用一个或多个 --executable 指定实际程序，或 --reset 恢复跟踪启动程序 |
| session list | 查看最近持久化的会话，可选 --game。运行中时长以最近计时点为准 |
| session update | --id、--if-revision、--seconds，手工修正已结束会话 |
| session remove | --id、--if-revision、--yes，逻辑移除已结束会话 |
| rule detect | --installation，检查本机程序旁的引擎标记和存档目录，不绑定候选 |
| rule show | --installation，返回当前规则、已解析的位置、作品修订和规则修订 |
| rule import | --installation、--file、--if-revision 作品修订，--dry-run 预览实际位置或 --yes 确认 |
| rule export | --installation，不带 --json 时直接输出可导入的 JSON |
| save backup | --installation，可选 --name，内容未变返回原快照且 unchanged 为 true |
| save list | --installation，按创建时间倒序列出版本的快照 |
| save diff | --installation、--id 目标快照，可选 --from 起点快照，默认以当前本地进度为起点 |
| save update | --id、--if-revision 快照修订，以及 --name、--note、--lock 或 --unlock |
| save export | --id、--directory，导出到尚不存在的目录，包括 manifest.json 和各根内容 |
| save restore | --installation、--id，先用 --dry-run 预览，执行时传入 --plan 和 --yes。Steam 安装实例还需 --allow-steam |
| save recover | --installation、--mode resume 或 rollback，先用 --dry-run 取得本次续办或回滚的 plan，再用 --plan 和 --yes 确认 |
| remote add | --name、--url 和 --yes 登记私人 Git 数据仓库。可选 --keep 设置各版本的普通快照保留数，默认 3 |
| remote list | 查看本机目标、仓库身份和本机版本与远端版本的对应关系 |
| remote remove | --name、--yes，仅解除本地关联，保留远端内容与本机快照 |
| sync inspect | --remote 目标名，列出版本 ID、快照、过期记录、异常标签、去重容量和缓存占用 |
| sync run | --remote、--installation，首次连接其他设备的版本须指定 --remote-edition。--dry-run 预览，--yes 合并该版本的已结束会话和快照 |
| sync download | 参数同 sync run，另传 --id 快照 ID。只从该标签取回一份锁定快照，不上传记录或覆盖存档 |
| library scan | --root 指定目录、EXE 或 Windows 快捷方式，可选 --depth 0 至 32（默认 3）、--ignore 文件或目录名（可重复）、--steam 读取指定 Steam 库 |
| library watch | Windows 指定 --root 目录，可选 --depth、--ignore、--steam。保存该目录的扫描条件并启动持续监听 |
| library watched | 列出目录监听、最近状态与未登记的候选路径。后台停止时返回最近一次结果 |
| library unwatch | --id 移除该目录的监听，保留游戏库和实际文件 |
| game add | 必填 --title，可选 --edition 和 --executable，创建作品和版本，可登记已有程序 |
| game install | --id、--edition、--executable，支持 --if-revision。为已有作品登记安装实例，同名版本复用，新版本与安装实例一起写入，仅记录路径 |
| game relocate | --id、--installation、--executable、--if-revision，以 --dry-run 预览或 --yes 确认。只改路径并保留原实例 ID |
| game list | 列出有效作品，允许 --status 筛选 |
| game search | 以 --query 执行字面子串搜索，百分号与下划线也按原文查找，可叠加 --status 筛选 |
| game show | 以 --id 精确读取 |
| game update | --id 和至少一项 --title、--status，支持 --if-revision |
| game remove | --id，仅逻辑移除，--dry-run 预览，--yes 明确确认，支持 --if-revision |
| game launch | 仅 Windows。--id 与 --dry-run 预览，多实例时指定 --installation。确认时以 --yes 替换 --dry-run，并传入 --installation 和 --if-revision |
| metadata search | --source 和 --query，联网查候选，不写入本地档案 |
| metadata show | --id，离线查看 external_ids、当前字段 fields 和来源明细 alternatives |
| metadata bind | --id、--source、--external-id，--dry-run 查看当前资料和候选，--yes 与 --if-revision 确认关联 |
| metadata refresh | --id、--source，用已关联的外部 ID 刷新，预览与确认同 bind |
| metadata set | --id、--field、--if-revision，--value 手工锁定或 --unlock 恢复来源优先级 |

来源可选 bangumi、vndb 和 steam。VNDB ID 保留 v 前缀，另外两站只用正整数。搜索词仅发给选定来源。站点评分分别位于 alternatives.rating 下，标签逐行存储。字段名包括 name_cn、original、english、aliases、description、developer、released、edition、cover、background、tags、characters、cast、related 和 rating。

通用选项 --data-dir 选择本机档案目录，--json 输出稳定字段。使用作品 ID 处理重名。移出库不会删除游戏和存档。后续按同一操作定义逐步加入其余命令与全局参数。

扫描返回 candidates、skipped 和 steam_libraries。候选的 installation_id 非空表示已登记该路径，matching_games 只列同名作品 ID。核对 executable、edition 和可选的 steam_app_id 后，分别用 game add 新建或 game install 关联。扫描本身不写库。

game add 和 game install 登记本机程序时可指定 --steam-app-id。确认后通过 Steam 请求启动，预览返回 steam_app_id。此时 pid 为空，请求送达不代表游戏进程已经出现。仅绑定 Steam 商店资料不会改变启动方式。

启动预览返回 id、revision、edition、installation_id、executable、working_directory、dry_run 和空 pid。请核对程序与工作目录，确认后使用同一档案、作品、安装实例和修订。成功时 pid 仅表示系统已创建进程。未选定唯一实例返回 AMBIGUOUS_INSTALLATION，缺少确认信息返回 CONFIRMATION_REQUIRED，修订已变化返回 REVISION_CONFLICT。只支持本机用户直接操作，尚未交付 Agent 授权、MCP 或审批服务。

确认启动时按需启动当前档案的计时后台。monitoring 表示后台是否可用。后台不可用时仍可离线启动。临时后台默认等待实际游戏进程出现，首次等待约 60 秒，最后一个游戏进程退出后延迟约 5 秒退出。需要从资源管理器或 Steam 独立启动时可先执行 daemon start 保持监听。手动停止后台会结束当前计时。

## 输出约定

成功包含 schema_version、ok、data；列表 meta 返回 count 和 next_cursor。错误包含 error.code、message、retryable 及可选 details。字段使用 snake_case，枚举用英文，时间为 UTC ISO 8601，时长为秒，容量为字节。错误码与语言无关。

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

## 完整命令族

game、library、metadata、save、sync、remote、session、stats、route、tag、collection、screenshot、note、rule、task、config、agent、mcp、doctor、schema、events 和 version。子命令公开 --help，schema list/show 和 agent capabilities 提供机器自发现。

完整版本支持 --jsonl、--quiet、--verbose、--non-interactive、--fields、--filter、--sort、--limit、--cursor、--profile、--timeout、--request-id、--async 及批处理 --stdin。请求 ID 用于追踪，幂等键用于防重。--yes 不提升身份。批处理逐项返回结果，部分失败仅重试失败项。
