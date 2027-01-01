# ATRIBOX 使用指南

[返回首页](../../README.md) · [English](README.en.md) · [下载 Windows x64 版](https://github.com/CialloKing/ATRIBOX/releases)

本文对应仓库当前代码。正在使用预览版 3 的玩家可查阅[随版本发布的桌面说明](https://github.com/CialloKing/ATRIBOX/blob/v1.0.0-preview.3/docs/design/12-gui.md)。

## 快速入门

1. 从发布页的 **Assets** 下载以 `-portable.zip` 结尾的文件。完整解压到新的可写目录，保留 `portable.flag`，双击 `ATRIBOX.exe`。
2. 只想本地整理时，先在“添加作品 → 更换匹配与高级选项”选“离线添加”。首次添加默认用识别出的标题搜索 Hikarinagi。
3. 拖入一部作品的文件夹，核对程序和版本。选择“仅本地添加”，或选中联网搜索结果后点“添加并关联”。
4. 在游戏库选择作品，点“启动游戏”。如果有多个版本，用旁边的箭头切换程序。游玩结束后，在“游玩记录与计时”核对时间。
5. 打开“存档与快照 → 存档规则”，确认备份范围。先手动备份一次，在时间线上检查快照。

## 按任务查找

| 想做什么 | 对应指南 |
| --- | --- |
| 导入整个目录、识别 Steam 游戏 | [批量导入](library.md#批量导入与-steam) |
| 按拼音检索、整理收藏夹、保存筛选条件 | [搜索与分类](library.md#搜索与分类) |
| 改标题、切换封面、登录资料站 | [作品资料](library.md#补全和修订资料) |
| 选择汉化版、修改启动参数、移动游戏目录 | [版本与启动程序](play.md#版本与启动程序) |
| 核对时长、导出年度报告、隐藏作品 | [游玩与设置](play.md#查看游玩统计) |
| 找到存档、保留分支进度、恢复快照 | [游戏存档](saves.md) |
| 在另一台电脑接着玩，或只查看时长 | [同步中心](sync.md) |
| 调整语言、主题、动画或关闭行为 | [界面与托盘](play.md#界面与托盘) |
| 查找快捷键 | [浏览与快捷键](library.md#浏览与快捷键) |

## 安装与更新

Windows x64 提供三种下载包。请在同一版本的 **Assets** 中选择，`Source code` 是源码。

| 文件名结尾 | 适用场景 |
| --- | --- |
| `-portable.zip` | 首次试用或独立维护档案。程序与 `userdata` 在同一目录 |
| `-setup.exe` | 安装给当前用户或整机，按需添加快捷方式与资源管理器菜单。卸载保留档案 |
| `-headless.zip` | 仅使用命令行、MCP 和后台，没有桌面窗口 |

**升级到预览版 6** 前，先退出桌面程序和后台，另行保存旧程序、完整档案、游戏存档和密钥。预览版 3 至 5 可沿用原档案和同步目标。使用这些版本的便携版时，将新版解压到新目录，再将原来的 `userdata` 复制到新程序旁。预览版 1 或 2 需使用新档案和新的空同步目标，保留原目标，请勿复制旧 `userdata`。

各预览版的程序版本号都是 `1.0.0`。更新脚本无法区分这些预览版，请直接查看发布页。其他版本可用包内 `update.ps1` 手动检查，明确指定 `-Apply` 才会执行。详见[安装与更新命令](../design/17-build-release.md#安装与更新)。

## 档案与换机

Windows 默认数据库为 `%LOCALAPPDATA%\ATRIBOX\data\atri.db`。在程序旁放置 `portable.flag` 可改用同级 `userdata`。显式传入 `--data-dir` 的优先级最高。便携档案换机时请先运行 `ATRIBOX.exe --choose-device` 核对身份，或使用 `device list` 和 `device select`。参阅[换机与重新授权](../design/03-database.md#便携档案换机)。活动数据库请存放在本机磁盘。

便携版的 Git 同步、连接测试和程序更新在程序旁的 `userdata\temp` 暂存文件。更新脚本将旧程序文件保留在 `rollback` 供回退。移动或删除便携版前，若启用了登录启动或持续监听，请先关闭这两项，再退出程序和后台。确认同步和更新已结束后，可清理 `userdata\temp` 内的残留文件。请保留 `userdata\objects` 和 `atri.db`，它们共同保存存档快照。账号授权仍使用 Windows 凭据管理器。

程序只打开格式版本为 1 且与当前建表定义匹配的数据库。开发期不迁移旧库。若出现 `UNSUPPORTED_SCHEMA`，请保留原库，用 `--data-dir` 指定新目录。详细规则见[数据库设计](../design/03-database.md#开发期数据库)。

在“设置”中打开“数据库备份与恢复”，或运行 `atribox-cli database backup --json` 手动保留一份。日、周和升级前副本分别保留 7、4、3 份。副本包含隐私记录，请另行离线保存整个档案和密钥。桌面启动检查失败时进入只读恢复窗口。恢复只写新目录，参见[备份命令](../design/13-cli.md#数据库备份与恢复)和[恢复范围](../design/16-error-recovery.md)。

## 其他平台和工具

Linux x64 和 Apple Silicon 用户可参考[源码构建](../development/README.md#linux-和-macos-桌面)。需要批量操作或接入助手时，参阅[命令行与 MCP](../development/automation.md)。
