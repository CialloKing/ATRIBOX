# 08 存档规则、快照与恢复

## 确认范围

`rule detect` 先列出已确认的根，保留原选择器和排除项。随后按 SQLite 引擎标记和常用目录查找候选，同一位置优先显示引擎依据。内置规则覆盖 KiriKiri、Ren'Py、SiglusEngine、RealLive、BGI、Artemis、NScripter、Unity、RPG Maker、TyranoScript 和 NW.js。Windows 还可根据 UnityPlayer.dll 和程序同名的 _Data/app.info 推测当前用户注册表中的厂商和产品子树。只列提示，不在识别时读取注册表。

候选按用途标记为 save、registry、cache、screenshot、settings 或 unknown。confidence 为 confirmed 表示来自已确认规则，medium 和 low 均需核对。evidence 给出根 ID、标记文件、常用目录名或文件变化类型。目录用途是推测，确认前应逐项检查收录和排除范围。

## 对比运行前后的变化

在游戏目录之外保存首次采样的 UTF-8 JSON。手工运行游戏、保存并退出后，执行第二条命令。第二次返回的 candidates 只列出新增和大小或修改时间有变化的文件。两次采样都不会启动游戏、保存规则或创建快照。

```text
atribox-cli --json rule observe --installation <安装实例> > before.json
atribox-cli --json rule observe --installation <安装实例> --file before.json
```

采样只检查程序目录及其下两层子目录，最多访问 4096 项。排除程序本身、以点开头的名称、目录联接、符号链接和活动档案。首轮只返回相对路径与文件元数据的摘要。跳过已删除文件，不读取存档内容，无法发现大小和修改时间均未变的改写。超过上限请手工选择位置。程序路径、安装实例或作品修订有变化时重新采样。

每条规则有作用版本、根变量、相对路径、文件或注册表选择器、用途与排除模式。根包括游戏目录、文档、漫游与本地应用数据、已保存游戏、用户目录和 Steam 用户数据。JSON 交换带 schema_version，导入时解析变量、预览路径和动作。跨目录规则分配独立 root_id。缓存、截图与机器设置单独分类。

## 规则文件

使用 `rule detect` 查看存在的候选目录，核对后将需要的根写入 JSON。检测不会授予任何写入权限。示例同时选择一个目录和单个文件。

```json
{
  "schema_version": 1,
  "auto_exit": true,
  "keep": 30,
  "roots": [
    {"id": "slots", "base": "game", "path": "savedata", "exclude": ["*.tmp"]},
    {"id": "progress", "kind": "file", "base": "game", "path": "progress.sav"}
  ]
}
```

`base` 可以是 game、profile、documents、roaming、local、saved_games 或 steam_userdata。相对路径使用正斜杠。Windows 当前用户注册表使用 hkcu 与 registry 类型，路径从 Software 下的厂商和产品子树开始。各根必须独立，不能覆盖程序或活动档案。导入先用 --dry-run，核对 resolved 后用相同的作品修订和 --yes 确认。

桌面和 `rule export` 导出已保存的规则。手工选择的 absolute 位置会优先转为游戏目录或已知系统目录下的相对路径，原规则不变。无法转换或排除项含绝对路径时返回 NON_PORTABLE_RULE，不输出本机路径。交换前仍应检查自定义名称、相对目录和排除项。

导入不支持的规则版本返回 UNSUPPORTED_RULE_SCHEMA。无法解析根变量时返回 SAVE_BASE_UNAVAILABLE 或 STEAM_USERDATA_UNKNOWN。单个位置的问题用从 0 开始的 roots 下标定位。解析失败不会覆盖已确认的规则。

## 后台备份

通过 ATRIBOX 启动会按需运行后台。从资源管理器启动前可用 daemon start 开启持续监听。只有实际运行的安装实例使用已确认的规则。用 rule show 查看 activity 和 last_result。运行期间为 playing，等待退出备份为 pending，空闲为 idle。上次结果为 saved、unchanged 或具体错误码。

- auto_exit 默认开启。退出后等待一秒再采集，间隔一秒重新核对全部内容。遇到写入未完成等临时失败会重试，意外中断的退出任务在后台下次运行时继续处理。
- interval_minutes 为 1 到 1440 时定时备份，默认 0 关闭。on_change 默认关闭，开启后约每两秒检查文件大小、修改时间与注册表内容，变化后进行完整校验。
- hotkey 默认关闭。开启后在游戏运行期间按 Ctrl+Alt+F8 为所有已开启此项的运行中安装实例创建快照。快捷键被占用时返回 HOTKEY_BUSY。
- keep 控制各版本自动快照的保留数量，默认 30。手动、恢复前、锁定以及路线已关联的快照另计。同步取回的分叉快照会锁定。
- 桌面保存规则前可查看预计淘汰项。`rule import --dry-run` 的 expire_after_next 列出按当前时间线和新策略，在下一次新建自动快照时预计淘汰的快照 ID。确认规则或复用未变化快照都不会触发淘汰，届时按实际锁定和路线关联重新计算。本机清理不删除内容对象或其他目标的副本。

## 快照

桌面保存规则前可展开详情查看收录和排除项。对已确认的规则运行 `save backup --installation <安装实例> --dry-run`，按根查看 included 中的逻辑相对路径和字节数，以及 excluded 中实际跳过的文件或目录。排除的目录不展开。单文件根使用 file，注册表根使用 registry.cbor。预览不写内容对象或时间线，正式备份会重新读取和验证。

本地对象按 BLAKE3 摘要存放。目录项使用根 ID 与相对路径，单文件和注册表项分别使用 file 与 registry.cbor。排除模式使用 * 和 ?，对文件名、相对路径和上级目录生效。清单记录逻辑位置，实际路径只取自本机确认的规则。导出目录包含本地名称和备注，分享前请检查隐私。

时间线的“上次同步”按目标显示最后确认的保存或淘汰结果，悬停可查看时间。成功同步、单份取回和确认清理会更新相应记录。预览、检查或失败不刷新结果。打开时间线不联网，其他设备后续操作可能改变远端实际状态。解除目标关联后相应记录从本机移除。

退出后等待写入稳定，确认文件集合、大小和修改状态在读取期间未改变。内容一致跳过。运行中定时、文件变更或快捷键快照由用户启用，无法确认一致性则跳过并说明。名称、备注、路线、锁定、截图关联及累计时长由本地时间线维护。Git 不上传截图或私人笔记。

清单记录格式版本、快照 ID、逻辑父快照、存档范围、设备、时间、规则版本、游戏版本、可选程序指纹与各条目位置、大小和内容摘要。先写对象，完整校验后再发布清单。默认每个范围本地 30、Git 3、其他目标 10 个自动快照。可按数量、天数、空间和手动策略调整。锁定和冲突快照不参与自动淘汰。

## 恢复协议

Windows 本机恢复示例，先关闭游戏和启动器。核对预览中的解析路径与 changes，再将 plan 原样传回。期间内容或规则有变会要求重新预览。Steam 安装实例默认仅备份，确认云存档状态后才可加 --allow-steam 执行，不改动 Steam 设置。

```text
atribox-cli --json save restore --installation <安装实例> --id <快照> --dry-run
atribox-cli --json save restore --installation <安装实例> --id <快照> --plan <预览标识> --yes
```

写入失败且已复核恢复前内容时返回 RESTORE_ROLLED_BACK。出现 RECOVERY_REQUIRED 或写入时被中断，请在同一安装实例上运行 save recover，指定 --mode resume 续办或 --mode rollback 回滚。两种操作都要重新预览并确认。未处理前暂停该版本的启动、备份和规则变更。发现第三方写入的新内容会返回 RECOVERY_CONFLICT，保留现场。请先另存该进度，再核对恢复前快照和目标快照。

完整协议含后续远端传输步骤。

1. 取得存档范围独占权，检查游戏进程、已确认路径、规则和版本。未知版本提示，不兼容版本阻止自动恢复。
2. 下载到暂存区，校验清单和每个内容块，重组后复核文件。预算包括暂存、解压、回滚副本与现有数据共存。空间不足保留原件。
3. 展示创建、替换、移除和注册表差异，保留恢复前快照。执行前再次核对授权、进程和文件修订。
4. 逐根记录操作日志。同卷优先采用安全替换，跨卷或注册表保存每一步的旧值。恢复范围只包含已确认的条目。
5. 复核目标字节并提交当前状态。失败反向补偿，中断后进入 [恢复模式](16-error-recovery.md)。下载游戏本体不得覆盖存档。

验收时比较文件集合、逐文件字节与注册表值，特别检查失败后原始进度可用。
