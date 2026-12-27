# 03 本地数据模型

每个档案一个本地 SQLite 数据库。活动库不跨机器共享，不把数据库文件提交到同步仓库。移动硬盘上的便携库一次由一台主机管理，拔出前停止写入并关闭连接。

## 第一版物理模型

| 表 | 关键列与约束 |
|---|---|
| devices | 随机 UUID 和玩家指定的名称，不采集硬件指纹。current_device 只返回 active 为 1 的记录。部分唯一索引约束活动身份，开库时要求恰好一个 |
| games | id TEXT PRIMARY KEY，title TEXT 非空，status TEXT 枚举，revision INTEGER 正数，created_at、updated_at 和可空 deleted_at 为 UTC 时间 |
| editions | id TEXT PRIMARY KEY，game_id 外键，name TEXT，同一作品内名称唯一 |
| installations | id TEXT PRIMARY KEY，edition_id、device_id 外键，executable TEXT 本机绝对路径，path_key TEXT 用于设备内去重，唯一键为设备与 path_key |

```mermaid
erDiagram
  GAME ||--o{ EDITION : contains
  EDITION ||--o{ INSTALLATION : installed
  DEVICE ||--o{ INSTALLATION : hosts
  EDITION ||--o{ SESSION : played
  EDITION ||--o{ SNAPSHOT : captures
  SNAPSHOT ||--o{ SNAPSHOT_ENTRY : owns
  REMOTE ||--o{ DELIVERY : tracks
```

标题可重复，任何修改必须指明作品 UUID。新建时同时生成默认版本，安装可空。状态使用 unplayed、wishlist、playing、completed、paused、dropped。更新时校验调用者提供的 revision，提交后递增。移除设置 deleted_at 并解除本机安装关联，不接触实际游戏文件。版本与记录保留供后续导出和合并。

`local_installations` 和 `local_programs` 只返回当前设备的安装和计时程序。登记路径、监听目录、异步任务、当前快照按设备隔离。作品、版本、会话和快照历史由整个档案共享，其他设备的当前快照受删除和自动淘汰保护。不能移出仍在其他设备上登记安装实例的作品。

## Bangumi 收藏

`reviews.comment` 保存独立短评，`note` 仅用于作品笔记。`bangumi_account` 每份档案至多一行，记录账号数字 ID、随机授权代号和允许写回的字段。`bangumi_baselines` 按作品、条目和字段保存已确认相同的内容摘要。解除关联或恢复数据库副本时移除关联并级联删除基线，保留个人记录。令牌不入库。

## 传输记录

`transfers` 按目标、版本和模块记录普通同步。`dirty` 以本机改变的会话或快照 ID 去重，`synced_at`、`incoming` 和 `fork` 分别记录上次成功时间、最后核对的待下载数量和存档分叉。未检查时 `incoming` 为 NULL。解绑安装实例保留版本状态。`sync_events` 按目标及启动、退出、定时事件保存票据与到期时间。

`automatic` 标记常驻后台可处理的队列项。首次排队时 `attempts` 为 0，`ticket` 在合并本机变更或重新退避时更新。只有传输开始时读到的票据仍有效，成功后才清除相应待办，保留上次成功状态。修改同步策略、隐藏作品或切换设备会撤销相应授权。恢复数据库清空队列并关闭后台重试。`transfer_history` 在每次执行结束后保存同步目标 ID、完成时间（UTC 秒）、涉及的作品 ID、上下行字节、重试次数和错误码。多作品共用一次传输时只记一条。作品 ID 用于按当前权限过滤，不存路径、地址、凭据和错误正文。删除目标时级联移除其传输记录。系统 Git 无法计量的字节为 NULL。

## 开发期数据库

首次正式发行前只维护[一份建表脚本](../../src/database/database.cpp)。直接修改当前定义，用新建档案开发和验收，不手动递增结构版本，也不保留历史建表脚本、旧库适配或迁移链。首次正式发行时确定支持基线，此后的迁移按已发布档案的实际需求设计。

每个进程首次需要结构标识时，用这份脚本建立内存参照库。按类型和名称排序，取主库 `sqlite_schema` 中表、显式索引、视图和触发器的类型、名称、所属表和定义，计算 BLAKE3 摘要。表中数据、SQLite 内部对象和临时视图不参与。定义以 SQLite 保存的 SQL 文本为准，单纯调整定义内部的排版也可能改变标识。

新建档案在建表事务内写入 `PRAGMA user_version=1`。开发期同一格式版本可能对应不同结构，开库、备份和恢复均要求格式版本为 1 且完整结构摘要一致。任一不符时返回 `UNSUPPORTED_SCHEMA`，保留原件。可用 `--data-dir` 选择新档案。

验收沿用 `library.lifecycle`，用临时库验证创建、写入和当前备份恢复，再分别模拟格式版本不符和同版缺少字段，确认拒绝操作且原文件保持不变。日常开发无需构建历代程序。

## 随业务增加的表

| 阶段 | 表与键 | 约束 |
|---|---|---|
| 启动 | installations.default_preset、last_preset 和 launch_presets | 同一安装实例内方案名唯一。定义包含本机参数和环境，仅保存在档案及其数据库备份中。恢复副本时清除本机信任和交接等待，恢复内置默认方案 |
| P2 | external_ids、metadata_fields、steam_apps | 同一来源的外部 ID 不能静默改绑。锁定字段不能刷新覆盖。移除安装实例时解除对应的 Steam 关联。`metadata_fields` 的本地字段 `steam_playtime` 以 AppID 为来源，只保存关联版本 ID 和历史差额秒数，不参与站点资料选择和资料同步 |
| P3 | tracked_programs、sessions(id, edition_id, device_id, started_at, checked_at, elapsed_ms, pauses, state, deleted_by, revision, tick_ms, processes)、session_edits | 同设备每个版本只有一条运行中会话。pauses 按原始有效毫秒记录暂停位置及长度。修订前保存旧值。已删除会话的 deleted_by 为 NULL 时仅本机移除，UUID 为确认同步删除的设备 |
| P4 | rule_catalog、save_rules、snapshots、save_heads、restore_journal | 规则绑定安装实例，自动备份按运行事件去重。快照清单记录版本、逻辑父快照和条目，恢复日志记录前后快照与每步进度 |
| P5 | remotes、sync_bindings、snapshot_sync(snapshot_id, remote_id) | 首次同步后保存仓库身份和版本映射。会话保留原始设备 ID，外来设备不注册成本机设备。每个快照按目标记录最后确认的状态和 UTC 时间，本机删除快照或解除目标时相应记录随之删除 |
| P5 | snapshot_removals(id, edition_id, parent_id, revision, deleted_by) | 独立保留已移除 ID 和父链。deleted_by 为空只阻止本机重新导入，设备 UUID 表示可随快照同步的删除。受本机引用保护的副本可以保留，snapshot_sync 区分 present、expired 和 deleted |
| P6 | remotes.options、deliveries(remote_id, batch)、transfers(remote_id, edition_id, module)、sync_events(remote_id, event) | 为各目标保存已确认根标识和批次、待传版本、票据、失败次数、到期时间和错误码。会话删除沿用修订记录，目标淘汰保存在远端批次，已验证块按档案和目标缓存在 transfers 目录 |
| P6 | sessions、snapshots、snapshot_removals 的 source_remote | 空字符串标识本机创建。接收快照或新修订时记下来源目标的本机 ID。解除关联保留该值，防止旧副本被当成本机数据转发。此字段不写入传输清单 |
| P6 | sync_routes(remote_id, game_id) | 按本机作品 ID 限制 Git 和标准存储目标的会话与存档方向、类型和手动触发。未设置时跟随目标。分类仅参与预览与确认时的选择，解除目标级联删除设置 |
| P6 | library_sync(remote_id, game_id, heads) | 按标准存储目标和作品保存逐字段确认过的事件 ID，用共同版本判断离线修改。未选字段不推进，解除目标时只删除本机关联 |
| P7 | grants、approvals、receipts、audit、undo、tasks、task_items、events | 保存授权摘要与范围、一次性计划、按身份隔离的回执、脱敏审计、修订保护的撤销前值、逐项任务检查点和事件序号 |
| P8 | games.hidden、privacy、private_sync、routes、screenshots | 在普通查询前排除隐私作品。口令验证值和逐目标权限分开保存，任务按隐私变更代次复核。笔记随路线记录，标签复用 metadata_fields。快照受外键保护，剧透截图不可作背景 |

`installations.launch_requested` 只记录本机发出的交接请求，不作为运行或计时依据。`sessions.installation_id` 是本机继续游玩的提示，无法确认或解除关联时为空，不写入同步记录。`collections` 保存分类顺序和固定的 favorites 收藏夹，`collection_members` 按分类和作品组成唯一键，成员顺序相互独立。删除分类只级联解除成员关系。`reviews` 和 `personal_tags` 按作品 ID 保存个人评价和去重标签，沿用作品修订。`screenshots.digest` 记录 PNG 字节摘要，`snapshot_id` 为空表示未关联。截图可先于快照取回，因此保留关联 UUID，不用外键阻止快照淘汰。手工关联时确认快照属于同一作品，读取时也按作品限定。截图本地 PNG 存于档案的 screenshots 目录，桌面偏好存于 desktop.ini。

## 并发与升级

每个连接开启外键与有限忙等待。本地 WAL 允许并发读，改动使用短写事务。读取一条记录和附属项时保持一致视图。写入先取得写锁再核对修订，受影响行为零时区分目标不存在和修订过期。网络、大文件和用户确认放在事务外。

先检查 `application_id`、`user_version` 和实际结构，再开启 WAL。空库在事务内建表，取得写锁后再检查一次，失败回滚。拒绝接管其他应用的数据库。

已有档案在打开写连接时按 UTC 日期检查每日和每周备份。SQLite Online Backup 复制包含已提交 WAL 的一致视图，校验后按组保留。升级前另存一份。恢复先核对摘要、应用标识、格式版本、结构、完整性和外键，再发布到新目录。外部文件和授权处理见[异常恢复](16-error-recovery.md)。

## 便携档案换机

先在原设备结束游戏与存档操作，完成或暂停任务，关闭桌面并停止后台。安全弹出移动硬盘，换机后仅在一台机器使用档案。首次登记作品时自动生成当前设备的随机 ID。打开同一档案会沿用上一次选择，**不会自动判断是否换机**。未选好设备前不要启动游戏、监听目录或执行同步。

桌面可从“设置 → 便携档案与设备”改名、新建和选择。Windows 便携版换机时可先运行 `ATRIBOX.exe --choose-device`，在载入已有游戏库之前选择设备。取消则退出。新建和改名独立保存，只有确认切换才更改设备身份。

1. 通过 `device list` 核对 `current_id`，可用 `device rename --id <原设备ID> --name 台式机 --yes` 命名。
2. 初次使用另一台设备，运行 `device create --name 笔记本 --yes`，记下 `id`。返回已登记的设备可直接选用原 ID。
3. 用 `device select --from <当前ID> --id <目标ID> --dry-run` 查看影响，核对后把 `--dry-run` 换成 `--yes`。如有游戏运行、启动交接、待恢复存档、使用中的版本或后台未停止，先处理完再切换。
4. 在新设备上用 `game install` 登记已有版本的本机程序，核对存档规则、计时程序、监听目录和同步目标。改用另一设备不会更改此前的安装路径。在两台设备间共用档案时，历史快照都可见，当前进度分别记录。

实际切换会撤销现有助手授权和待审批操作、私密同步授权、Bangumi 账号关联及写回权限。目标设备的启动方案保留，恢复直接启动并要求重新信任其他方案。同步目标及其凭据引用仍在档案中，换机后需自行核对地址与本机凭据。未发生实际切换时不会清除授权。
