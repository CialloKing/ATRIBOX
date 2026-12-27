# 命令行与 MCP

先按[构建指南](README.md#windows-桌面)生成本地安装目录。若使用发布包，将下例的 `$cli` 改为包内 `atribox-cli.exe` 的路径。

## 试用本地游戏库

以下 PowerShell 命令在临时目录中创建一个独立的示例库。仅登记标题即可使用，传入 `--executable` 可以同时登记已有的程序。

```powershell
$cli = '.\build\stage-desktop\atribox-cli.exe'
$demo = Join-Path $env:TEMP ('atribox-demo-' + [guid]::NewGuid())
& $cli --data-dir $demo agent capabilities --json
$game = (& $cli --data-dir $demo game add --title '夏日' --edition '原版' --json | ConvertFrom-Json).data
& $cli --data-dir $demo game update --id $game.id --if-revision $game.revision --status playing
& $cli --data-dir $demo game search --query '夏'
& $cli --data-dir $demo game remove --id $game.id --dry-run --json
```

预览不会删除记录。要移出库，使用 `--yes` 确认，可用 `--if-revision` 指定已审阅的修订。磁盘文件会保留。更多参数与退出码见 [CLI 协议](../design/13-cli.md)。

在 Windows 上，可以用 `& .\build\stage-desktop\ATRIBOX.exe --data-dir $demo` 查看上面的示例库。要登记并预览自己信任的本机程序，请把下例中的路径换成实际路径。

```powershell
& $cli --data-dir $demo game install --id $game.id --edition '原版' --executable 'D:\Games\夏日\game.exe'
$plan = (& $cli --data-dir $demo game launch --id $game.id --dry-run --json | ConvertFrom-Json).data
$plan
```

核对 `executable` 与 `working_directory` 后，明确要启动时再执行下面的命令。返回 PID 表示系统已创建进程。作品自动转为“游玩中”，已通关的作品保留原状态。后续修改使用启动结果中的 `revision`。

```powershell
& $cli --data-dir $demo game launch --id $game.id --installation $plan.installation_id --if-revision $plan.revision --preset $plan.preset_id --preset-review $plan.preset_review --yes --json
```

## 自动化与 MCP

先运行 `atribox-cli agent capabilities --json` 和 `atribox-cli schema show --operation game.list --json`。将 `atribox-cli --data-dir <档案目录> mcp serve` 配置为宿主的 stdio 子进程，默认仅开放本机只读查询。普通 CLI 默认拥有档案所有者权限，助手使用独立受限入口。

- [批量处理、分页和退出码](../design/13-cli.md#自动化入口)
- [MCP 工具和资源](../design/14-mcp.md)
- [授权、一次性审批、任务和撤销](../design/15-agent.md)
- [随包 ATRIBOX Skill](../../skills/atribox/SKILL.md)

用 `atribox-cli version --json` 核对应用、数据库、同步协议、快照清单、CLI 和 Agent API 的版本。整库备份和恢复只开放给本机所有者。
