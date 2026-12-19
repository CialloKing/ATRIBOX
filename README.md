# AtriBox

本地优先的 Galgame 管理器。把作品、发行版本和设备安装位置分开管理，让同一作品可以有多种启动方案和独立的存档历史。

**开发阶段 · P0**　[产品规格](docs/spec.md) · [GitHub Issue #1](https://github.com/CialloKing/AtriBox/issues/1) · [路线图](ROADMAP.md) · [English](README.en.md)

P0 聚焦离线游戏库和命令行。桌面、游戏启动、计时、存档和多端同步、MCP 仍在规划中。用户的 Git 数据仓库与本源码仓库完全分开。

## 构建

需要 C++20 编译器、CMake 3.25+、Ninja、Git 与可用的 vcpkg。将环境变量 VCPKG_ROOT 指向 vcpkg 根目录。首次构建需要获取清单中的依赖。Windows 使用 Visual Studio 的 x64 开发者 PowerShell。

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
```

Linux 将预设名换成 `linux-release`。构建路径为 `build/<预设名>`。P0 不需要 Qt。

## 试用本地游戏库

以下 PowerShell 命令在临时目录中创建一个独立的示例库。仅登记标题即可使用，传入 `--executable` 可以同时登记已有的程序。

```powershell
$cli = '.\build\windows-release\atribox-cli.exe'
$demo = Join-Path $env:TEMP ('atribox-demo-' + [guid]::NewGuid())
& $cli agent capabilities --json
$game = (& $cli --data-dir $demo game add --title '夏日' --edition '原版' --json | ConvertFrom-Json).data
& $cli --data-dir $demo game update --id $game.id --if-revision $game.revision --status playing
& $cli --data-dir $demo game search --query '夏'
& $cli --data-dir $demo game remove --id $game.id --dry-run --json
```

预览不会删除记录。要移出库，使用 `--yes` 确认，可用 `--if-revision` 指定已审阅的修订。磁盘文件会保留。更多参数与退出码见 [CLI 协议](docs/design/13-cli.md)。

Windows 默认数据库为 `%LOCALAPPDATA%\AtriBox\data\atri.db`。在程序旁放置 `portable.flag` 可改用同级 `userdata`。显式传入 `--data-dir` 的优先级最高。活动数据库请存放在本机磁盘。

## 设计文档

- [01 产品边界与术语](docs/design/01-product.md)
- [02 核心与进程](docs/design/02-architecture.md)
- [03 本地数据模型](docs/design/03-database.md)
- [04 游戏库与导入](docs/design/04-game-library.md)
- [05 元数据与匹配](docs/design/05-metadata.md)
- [06 启动方案与监控](docs/design/06-launcher.md)
- [07 会话与游玩时长](docs/design/07-playtime.md)
- [08 存档规则、快照与恢复](docs/design/08-save-management.md)
- [09 Git 数据仓库](docs/design/09-git-storage.md)
- [10 多目标同步协议](docs/design/10-sync-protocol.md)
- [11 授权、凭据与隐私](docs/design/11-security.md)
- [12 桌面交互](docs/design/12-gui.md)
- [13 命令行协议](docs/design/13-cli.md)
- [14 MCP 接入](docs/design/14-mcp.md)
- [15 Agent 与审批](docs/design/15-agent.md)
- [16 异常恢复与诊断](docs/design/16-error-recovery.md)
- [17 构建和发行](docs/design/17-build-release.md)
- [18 分期交付与验收](docs/design/18-implementation-plan.md)

## 贡献

遵循 [开发约定](AGENTS.md)。许可证见 [GNU GPL v3](LICENSE)。
