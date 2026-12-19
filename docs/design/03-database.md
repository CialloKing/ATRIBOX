# 03 本地数据模型

每个档案一个本地 SQLite 数据库。活动库不跨机器共享，不把数据库文件提交到同步仓库。移动硬盘上的便携库一次由一台主机管理，拔出前停止写入并关闭连接。

## 第一版物理模型

| 表 | 关键列与约束 |
|---|---|
| devices | id TEXT PRIMARY KEY，独立随机 UUID，不采集硬件指纹 |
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

## v2 与旧库兼容

v1 档案可直接查询。首次写入前，在取得写锁并复查版本后，从另一条只读连接执行 SQLite 在线备份。副本通过完整性、外键和必需列检查后保存为 `backups/upgrade-v1-<时间戳>-<UUID>.db`。迁移和检查在同一事务中执行，失败不提交。旧程序拒绝打开 v2 库。回退时请先关闭所有客户端，再将备份复制到**新的空档案**并命名为 `atri.db`，不要混用活动库的 WAL 文件。

v2 新增作品的外部 ID、按来源分别存储的字段，以及本机安装实例与 Steam AppID 的关联。一个来源的同一外部 ID 不能静默改绑到另一个作品。移除安装实例时级联解除对应的本机 Steam 关联。

## 随业务迁移增加的表

| 阶段 | 表与键 | 约束 |
|---|---|---|
| P2 | external_ids(owner, source, external_id)、metadata_fields(owner, field, value, source, locked) | 作品与发行版分别映射，锁定字段不能刷新覆盖 |
| P3 | sessions(id, edition_id, device_id, start, end, seconds, revision)、checkpoints(session_id, elapsed) | 每条会话独立，时长非负 |
| P4 | save_rules、snapshots(id, scope, parents, device_id, created_at, locked)、snapshot_entries(snapshot_id, root, relative_path, digest, size) | 兼容版本可显式共用 scope，逻辑父快照与 Git 提交父链分离 |
| P5–6 | remotes、deliveries(remote_id, object_id, revision, state)、tombstones、chunks、transfers | 目标游标独立，删除与目标淘汰分开 |
| P7–8 | tasks、approvals、audit、routes、notes、tags、collections、screenshots | 授权有时效，隐私条目在查询前过滤 |

## 并发与升级

每个连接开启外键与有限忙等待。本地 WAL 允许并发读，改动使用短写事务。读取一条记录和附属项时保持一致视图。写入先取得写锁再核对修订，受影响行为零时区分目标不存在和修订过期。网络、大文件和用户确认放在事务外。

通过 application_id 和 user_version 检查身份与结构。空库在事务内建表，失败回滚。拒绝接管未知非空库和更高结构版本。第一次引入升级前接入在线备份，逐版迁移、检查外键与完整性，再公布新版本。详见 [恢复流程](16-error-recovery.md)。
