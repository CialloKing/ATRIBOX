# 17 构建和发行

C++20、CMake Presets、Ninja 和固定基线的 vcpkg manifest。开发者用本机环境提供工具链位置，不提交绝对 SDK 路径。核心与 CLI 使用 SQLite3、CLI11、nlohmann/json、BLAKE3、Zstandard、libsodium 和 pugixml。封面同步通过 libpng 验证图片，无界面包包含它的运行库和许可证。libcurl 启用 SSH 特性，链接 libssh2 与 OpenSSL。Git 是可配置的系统程序。Windows 目标为 MSVC x64，Linux 为 GCC x64，macOS 为 Apple Clang ARM64。桌面特性使用同一 vcpkg 基线的 Qt 6.12.1 Widgets。引入新 Qt 系列前复核 Windows 10 兼容性。

GitHub 托管的 macOS ARM64 运行器容量不足，任务排队可能超时，因此 macOS CI 默认关闭。官方 macOS 二进制包仍暂停发布。Apple Silicon 用户可使用 `macos-desktop` 和 `macos-release` [自行编译](../development/README.md#linux-和-macos-桌面)。

## 构建与质量

[构建命令与预设](../development/README.md#构建)按平台分为 `windows`、`linux`、`macos`。`-release` 构建核心和 CLI，`-desktop` 另外启用 Qt Widgets、Concurrent 和 Network。Windows 两种预设都带游戏监控后台 `atriboxd.exe`。仅 Windows 桌面版包含按需申请管理员权限的存档监控程序 `atribox-monitor.exe`，与 `ATRIBOX.exe` 放在同一目录。该程序单独编译，静态链接 MSVC 运行库，仅依赖系统 DLL。在加载工具链前按桌面选项启用 vcpkg 的 `desktop` 特性，构建 Qt Base 与 Qt Image Formats。

桌面端默认内置 ATRIBOX 在 NextMoe 和 Hikarinagi 登记的公开 Client ID。发布方可在 CMake 配置时分别用 `ATRIBOX_NEXTMOE_CLIENT_ID` 和 `ATRIBOX_HIKARINAGI_CLIENT_ID` 覆盖，留空时使用默认值。使用自己的应用时，请按[浏览器登录](12-gui.md#浏览器登录)登记对应的回调地址和权限。不要将密钥或令牌传给构建系统。

Linux 的 `ATRIBOX` 和 macOS 的 `ATRIBOX.app` 在开发安装时保留 SDK 库搜索路径，需要保留对应的 vcpkg 安装树。macOS 使用动态 Qt 库，关闭 qtbase 的 framework 特性。当前基线将框架内的库名改写成 `@rpath/QtWidgets`，加载器在 SDK 的 lib 目录找不到同名文件。安装目录收集 vcpkg 动态依赖以及共享核心库。Windows 开发安装目录按实际依赖收集 Qt 运行库，另带 Windows 平台、JPEG 和 WebP 插件，使用本机 MSVC 运行库。正式打包另行验收。

Windows 配置和增量构建使用同一控制台编码。输入、输出代码页不一致时，Ninja 可能无法识别本地化的 MSVC 头文件列表。若 `ninja -C build/windows-desktop -t deps` 对包含头文件的目标显示零依赖，可在开发者终端执行 `chcp.com 65001`，再用 `cmake --preset windows-desktop --fresh` 和 `cmake --build --preset windows-desktop --clean-first` 重建依赖。

- 日常 push 和 PR 在 Windows Server 2022 x64 与 Ubuntu 24.04 x64 各构建一次桌面预设，运行完整测试及 Qt 离屏交互测试。每个构建再分别安装 `Headless` 组件与完整桌面内容，检查无界面目录不含 Qt、测试程序不进包以及共用文件的字节一致性。
- 每周一 03:17 UTC 和手动勾选 `headless` 时，只构建无界面预设，不下载 Qt、不安装 Qt 专用系统依赖，并用 `CMAKE_DISABLE_FIND_PACKAGE_Qt6=ON` 禁止查找 Qt。手动运行时不勾选 `headless` 会验证桌面构建，并生成和验收 Windows 三种候选包。
- 仅在手动运行时勾选 `macos` 才会额外启动 macOS ARM64 任务。该任务也遵循 `headless` 选项，独立于 Windows 和 Linux 构建，排队或失败均不阻塞双向交换。
- 每周与手动运行还会在 Windows 和 Linux 之间双向交换隔离样本。各端用自己的无界面安装目录运行 [exchange.py](../../tests/exchange.py)，传递模拟标准存储目录和预期结果，不复制活动档案或游戏目录。Linux 在新运行器读取对端样本时，仅在该步骤将动态库搜索路径指向解包目录，用于查找间接依赖。交换用构建产物保留三天。日常 push 和 PR 不增加交换任务。
- Windows、Linux 和 macOS 使用动态 vcpkg 依赖。`atribox-core` 构建为共享库，由 CLI、Windows 后台和 Qt 桌面复用，减少重复链接。Windows Release 仍采用链接时优化与未使用代码消除。不使用 UPX。
- 核心库只显式导出入口共用的接口，内部实现默认隐藏。可执行文件和共享库使用相同编译器、运行库和版本成套交付，更新时一并替换，不承诺独立的跨版本 C++ ABI。
- 主要测试入口为 Application API，使用临时真实数据库、文件和隔离 Git 远端。CLI 检查退出码和 JSON，MCP 检查协议边界，GUI 检查启动与关键交互。保留风险高的回归，不测简单访问器。测试目标独立，禁止进包。
- 记录机器、缓存状态、样本量和重复测量结果。初始目标为冷启动 2 秒、热启动 800 毫秒、CLI 简单查询 100 毫秒以内。基础检索 1000 款 50 毫秒、10000 款 200 毫秒以内。后台空闲 CPU 0.2% 和内存 30 MiB，GUI 空闲内存 150 MiB。完整便携 ZIP 争取 50 MiB 内，无 GUI ZIP 争取 15 MiB 内。这些数值是目标。

## 动态链接本机验收

2026-12-22 在 Windows 10 x64 19045、MSVC 14.51 上重建两个 Windows 预设。无界面测试 5/5、桌面测试 6/6 通过。检查导入表，确认桌面、CLI 和后台均载入 `atribox-core.dll`，无界面安装目录不含 Qt。

下表比较修改前后的 `cmake --install` 目录，包含依赖库、许可证和安装文档，不含额外分发的 MSVC 运行库、安装器及 ZIP 压缩。

| 安装目录 | 修改前 | 修改后 | 减少 |
|---|---:|---:|---:|
| 无界面 | 18.90 MiB | 13.08 MiB | 30.77% |
| Qt 桌面 | 56.95 MiB | 41.73 MiB | 26.71% |

仅保留系统 PATH，复用现有验收脚本中的包检查函数，使用隔离档案验证无界面及便携目录的启动、数据库备份和恢复，并从临时解包目录验证升级前备份。未操作个人档案或真实游戏文件。安装器编译、安装升级及 Linux/macOS 动态构建仍需另行实测。

## 安装与更新

Windows 候选包以 `ATRIBOX-<版本>-windows-x64-` 开头，例如 `ATRIBOX-1.0.0-windows-x64-setup.exe`。改名后沿用原安装程序 AppId 和 `AtriBox/` 凭据前缀。Windows 默认不区分路径大小写，已有档案目录可能保留原大小写。旧版更新脚本按大小写匹配线上包名，首次切换可使用下方的本地包更新命令。

| Windows x64 包 | 内容和档案位置 |
|---|---|
| `setup.exe` | 当前用户或整机安装。可选桌面快捷方式、PATH、登录时启动、`atribox:` 链接和文件夹右键扫描。链接只显示主窗口，扫描需确认。默认档案为 `%LOCALAPPDATA%\ATRIBOX\data`，卸载保留资料 |
| `portable.zip` | 解压到可写目录。保留 `portable.flag`，默认档案为同级 `userdata`，不注册系统集成 |
| `headless.zip` | CLI、MCP 和用户级后台，无 Qt。默认档案位置同安装版。可用 `--data-dir` 明确指定本机目录 |

便携模式按可执行文件旁的 `portable.flag` 识别。Git 输入输出、Git 子进程的临时目录、桌面同步连接测试和更新暂存区使用程序旁的 `userdata/temp`。即使另选档案，该位置也不变。便携临时目录不可用时，相关操作报错。SQLite 连接使用内存存放临时表和排序数据。游戏进程沿用原有环境。

便携更新结束时会清理本次下载和解压目录。用于回退的原程序文件单独保留在程序旁的 `rollback/<本次更新 ID>` 中。中途断电或进程被强制结束时，先核对程序和档案，再清理残留的临时文件。脚本不清扫其他任务的目录。

在程序目录运行 PowerShell。没有定时检查。默认查稳定频道，预览频道也会考虑正式版。`-SkipVersion` 仅对本次检查有效。在线检查只接受项目 GitHub Releases 返回的匹配包名、下载地址和 SHA256 摘要。以三段数字比较版本，同一版本号的预览和正式构建不能自动互换。

```powershell
.\update.ps1
.\update.ps1 -Channel preview -SkipVersion 1.1.0
```

先保存进度、结束任务、退出桌面并停止对应档案的后台。为自定义目录和其他用户的档案分别执行 `atribox-cli --data-dir $dir database backup --json`。另行离线保存完整档案和密钥。决定更新后才使用 `-Apply`。在线确认时传入刚核对的版本与摘要。脚本重查频道，若候选消失、版本或摘要变化，停止下载并要求重新确认。使用本地包时应从可信的校验清单取得对应摘要。

```powershell
$candidate = .\update.ps1 -Channel stable
$candidate | Format-List
# 核对版本、文件名、来源及摘要，决定更新后单独执行下一行
.\update.ps1 -Channel stable -ExpectedVersion $candidate.Version -Sha256 $candidate.Digest -Apply
# 或指定已下载的同类型包和预先核对的 SHA256
.\update.ps1 -Package $packagePath -Sha256 $expectedHash -Apply
```

安装版由安装向导执行，升级请选择原安装范围和目录。检测到旧程序和安装程序运行账户的默认数据库时，先调用随包 CLI 创建升级前备份。ZIP 更新默认保护当前档案，也可用 `-DataDir` 指定另一档案。ZIP 更新先核对包类型、必要文件和版本，再由现有 CLI 备份数据库，使用新 CLI 对同一份副本预览恢复。结构不兼容或验证失败时保留旧程序和原库。替换后重新检查版本和副本，保留便携标志和资料。替换或复核失败时尝试逐项回退，核对回退文件摘要与旧版 CLI，若文件被占用，按警告中给出的旧文件目录手动恢复。升级前备份失败时中止。旧库或缺失文件的处理见[恢复说明](16-error-recovery.md)。

## 生成和验收候选包

先在 x64 MSVC 开发者 PowerShell 7.3+ 构建 `windows-desktop`，准备 Inno Setup 6.7.4。输出目录必须是新目录。打包脚本默认复用 `build/windows-desktop`，可用 `-BuildDir` 指定其他桌面构建目录，无需另编译 `windows-release`。

```powershell
.\packaging\windows\package.ps1 -ISCC $isccPath -Output build\packages
powershell.exe -NoProfile -File .\packaging\windows\verify.ps1 -Packages build\packages
```

不需要安装版时，可对打包和验收命令都传 `-ZipOnly`，打包时省略 `-ISCC`。此模式只检查便携版和无界面 ZIP，不运行安装或卸载，也不接受 `-IncludeMachine`。完整候选验收仍需三种包。

CMake 分别扫描程序和 Windows、JPEG、WebP 插件的动态依赖，打包脚本另附本机的 MSVC 运行库。附依赖版本、许可证和桌面 Qt SBOM。解压后逐文件核对 SHA256，生成 `SHA256SUMS.txt`。Git 同步需要另装 Git。GitHub Actions 日常运行构建与测试，手动运行桌面构建时增加 Windows 打包、验收和候选包归档。正式发布需要另行授权。

完整验收脚本适用于未安装 ATRIBOX 的测试机。默认校验三包摘要、许可证及依赖说明，限制 PATH 为系统目录，使用临时档案测试启动、备份和恢复。各包按随附 Skill 发现操作和参数，使用限时授权通过 MCP 查询作品、异步备份存档、跟踪任务并确认拒绝越权恢复。各包还分别读取同一便携档案，核对作品、版本、安装实例和设备。当前用户卸载后逐文件核对测试数据库、备份、模拟程序及存档的摘要。脚本输出日志和临时文件路径。

手动触发桌面构建时还会传入 `-IncludeMachine`。此选项要求隔离测试机上的 64 位管理员终端，追加整机安装、协议与文件夹菜单注册检查，卸载后复核注册清理和档案保留。已有相应注册项时提前退出。Windows Server 构建机只能验证上述场景。干净 Windows 10/11 x64 需另行记录系统版本和运行库环境，复核首次启动、系统集成、升级和卸载。
