# 09 Git 数据仓库

数据仓库由玩家配置，与源码仓库独立。使用 PATH 中的系统 Git，通过参数数组调用底层对象与引用命令。每个目标使用独立的本地裸仓库缓存，无需切换玩家工作树。Git 不可用时仍可使用本地游戏库。P5 使用手动同步，已在本地裸仓库验证，未逐个验证托管平台。

## 使用方法

请先准备独立的空白私人 Git 仓库，并确认系统 Git 已能访问。支持已初始化的本地裸仓库绝对路径、HTTPS 和 ssh://git@主机/仓库 地址。不要在地址内填写令牌。下面的示例只操作临时裸仓库，需先将 $installation 设为要同步的安装实例 ID。

```powershell
$repo = Join-Path $env:TEMP ('atri-private-' + [guid]::NewGuid() + '.git')
git init --bare $repo
& $cli remote add --name private --url $repo --keep 3 --yes
& $cli sync run --remote private --installation $installation --dry-run --json
& $cli sync run --remote private --installation $installation --yes --json
& $cli sync inspect --remote private --json
```

第二台设备上登记同一目标后，用 sync inspect 核对 editions 中的版本 ID。首次同步时在预览和执行命令中都传入 --remote-edition 及该 ID。未指定时默认采用本机版本 ID。成功后记住映射和目标身份。预览会读取远端并构建独立的本地 Git 缓存，不向远端发布或改动时间线。

sync download 另接收 --id 快照 ID，可在汇总分支不可用时只读取 main 和指定标签。下载进入时间线，恢复到游戏目录仍需[单独确认](08-save-management.md)。自动和手动快照参与同步，恢复前生成的回滚点留在本机。冲突分支受保护，手动锁定的快照也不参与普通数量淘汰。

sync inspect 返回 logical_bytes、按内容 Blob 去重的 unique_bytes、引用可达对象的本地磁盘占用 reachable_bytes 和全部缓存文件的 cache_bytes。未取得托管方统计时 remote_physical_bytes 为 null。anomalies 中 missing 表示标签缺失，mismatch 表示内容冲突，orphan 表示未被汇总确认，cleanup_pending 表示尚未清理。

## 引用不变量

| 引用 | 可达内容 |
|---|---|
| main | 按设备和月份组织的会话记录、相应修订与删除标记、仓库和作品版本 UUID |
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

Git 排除本体、绝对路径、完整元数据、评分、笔记、凭据、截图与封面。需要时只同步 UUID 并手工绑定。普通小存档保持可读文件布局，大文件默认切为 16 MiB 块，清单指示顺序、长度及校验值。禁用 Git LFS。相同内容复用 Blob，加密后以实际密文对象为准。

## 发布一次变更

更新使用 [Git 条件推送和原子推送](https://git-scm.com/docs/git-push)，提交和树分别通过 [commit-tree](https://git-scm.com/docs/git-commit-tree) 和 [mktree](https://git-scm.com/docs/git-mktree) 创建。

1. 获取最新 main、saves 和受管 Tag 的实际对象 ID，保存明确的旧值。核对仓库归属与格式，保留用户其他引用。遇到未知布局不重置分支。
2. main 按会话 ID、修订和设备合并记录，按设备和月份组织 JSONL。仅快进，失败重新获取。快照按逻辑祖先识别冲突，合并保留集，应用本目标的淘汰规则。
3. 为新的单快照树生成无父提交和唯一 Tag，再生成汇总树和无父根。内容和索引未变不推送。既有 Tag 指向不同内容时停止并诊断。
4. 优先原子推送。更新 saves 和移除每个过期受管 Tag 时分别指定预期旧 ID，新引用预期不存在。远端变化则重新获取、合并和重试，不无条件强推。
5. 仅在确认远端不支持原子推送时改用分步流程。先创建新 Tag，再带条件更新汇总，确认汇总之后清理过期 Tag。并发写入可能使清理过时，无法保证安全时延后清理并重新对账。分支保护拒绝时提示配置问题。
6. 回执丢失时回读引用并对照待发布计划。汇总已生效但清理未结束时只补清理。未被汇总承认的孤立 Tag 先核对事务和冲突，不能直接删除。

## 验收

隔离环境准备两个克隆和真实裸库。验证根和所有 Tag 提交父数为零，单分支获取能重建全部保留快照，同一 Blob 只计一次。并发上传两条路线须都能恢复。删除旧快照时同时移出汇总和受管 Tag，核对独占对象的可达性。分别报告逻辑总量、去重内容量、本地可达对象体积、缓存和托管方提供的实际大小。不得承诺远端立即回收。
