# 编译与开发

[English](README.en.md) · [命令行与 MCP](automation.md) · [设计文档](../design/README.md) · [当前进度](../../ROADMAP.md) · [历史验收](../archive/README.md)

## 构建

需要 C++20 编译器、CMake 3.25+、Ninja、Git 与可用的 vcpkg。桌面预设还使用同一工具链的 C 编译器写入 PNG 长图。将环境变量 VCPKG_ROOT 指向 vcpkg 根目录。首次构建需要获取清单中的依赖。Windows 使用 Visual Studio 的 x64 开发者 PowerShell。

各平台都能单独构建无界面版，无需 Qt。桌面版额外启用 `ATRIBOX_DESKTOP=ON`。构建目录为 `build/<预设名>`。

| 平台 | 无界面版 | Qt 桌面版 |
|---|---|---|
| Windows x64 | `windows-release` | `windows-desktop` |
| Linux x64 | `linux-release` | `linux-desktop` |
| macOS Apple Silicon（自行编译） | `macos-release` | `macos-desktop` |

三个平台的预设均使用动态链接 vcpkg triplet。`atribox-core` 作为共享库供 CLI、Windows 后台和桌面程序共同使用。安装阶段收集程序实际依赖的共享库，Windows 候选包将它们与程序放在同一目录。可执行文件和共享库按版本成套交付，升级时一并替换。

从旧版静态构建目录切换时，首次配置加 `--fresh`，清除旧依赖路径缓存。

维护桌面界面时可单独构建[Qt 组件库与预览窗口](../../apps/desktop/components/README.md)，切换主题、检查控件状态或导出 PNG，无需打开游戏库。

## Windows 桌面

桌面预设通过 vcpkg 的 `desktop` 特性构建 Qt 6.12.1、JPEG 与 WebP 插件。使用 Visual Studio 集成的 vcpkg，或将独立 vcpkg 检出至 `vcpkg.json` 的 `builtin-baseline` 并引导工具。首次从旧 SDK 切换时，配置命令加 `--fresh`。Windows x64 使用 `x64-windows-release`，相同工具链和依赖配置可复用用户级二进制缓存。

```powershell
cmake --preset windows-desktop
cmake --build --preset windows-desktop
ctest --preset windows-desktop
cmake --install build/windows-desktop --prefix build/stage-desktop
$demo = Join-Path $env:TEMP ('atribox-demo-' + [guid]::NewGuid())
& .\build\stage-desktop\ATRIBOX.exe --data-dir $demo
```

本地调试也可以在构建后直接运行 `build\windows-desktop\ATRIBOX.exe`。构建会自动放好 Qt 平台插件、JPEG 和 WebP 解码依赖，无需设置 `QT_PLUGIN_PATH`。分发时请使用安装目录。旁边的 `atribox-cli.exe` 使用相同的档案选择规则。

## Linux 和 macOS 桌面

在 Ubuntu 24.04 安装构建工具和 Qt 所需的系统库。仅构建无界面版时可以省略第二条命令。

```sh
sudo apt-get install autoconf autoconf-archive automake libtool
sudo apt-get install libgl-dev libegl-dev libopengl-dev libglu1-mesa-dev libx11-xcb-dev \
  libxrender-dev libxi-dev libxkbcommon-dev libxkbcommon-x11-dev libxcb-cursor-dev libxcb-util-dev \
  libxcb-icccm4-dev libxcb-keysyms1-dev libxcb-shape0-dev libxcb-randr0-dev libxcb-xkb-dev \
  libxcb-image0-dev libxcb-render-util0-dev libxcb-xinerama0-dev libxcb-xinput-dev libxcb-sync-dev \
  libxcb-xfixes0-dev libxcb-glx0-dev libsm-dev libwayland-dev wayland-protocols \
  libfontconfig1-dev libxext-dev libxfixes-dev libxrandr-dev libxcursor-dev \
  libltdl-dev nasm \
  gperf fonts-noto-cjk
```

macOS 安装 Xcode 命令行工具并运行 `brew install autoconf autoconf-archive automake libtool cmake ninja`。桌面预设由 vcpkg 从源码编译 Qt 6.12.1，后续构建可复用二进制缓存。

```sh
preset=linux-desktop   # macOS 桌面版用 macos-desktop，无界面版用 macos-release
cmake --preset "$preset"
cmake --build --preset "$preset"
ctest --preset "$preset"
cmake --install "build/$preset" --prefix "build/stage-$preset"
```

运行 `build/stage-linux-desktop/ATRIBOX` 或打开 `build/stage-macos-desktop/ATRIBOX.app`。开发安装会收集共享库，需保留构建目录中的 vcpkg 安装树以加载 Qt 插件。桌面与 CLI 共用 `$XDG_DATA_HOME/atribox`，未设置时使用 `$HOME/.local/share/atribox`，也可用 `--data-dir` 指定档案。

Linux 和 macOS 可整理作品、查看会话、直接启动已登记的本机程序、手动备份和导出快照、管理同步目标。扫描仍识别 Windows 游戏目录和 `.exe`。Steam 协议启动、具名启动方案、进程计时、目录监听、自动备份、窗口截图、注册表和覆盖恢复依赖 Windows。Linux 和 macOS 的直接启动不会自动创建会话或计时。

## 无界面构建

Windows 使用以下预设。Linux 和 macOS 的预设名见[对照表](#构建)。

```powershell
cmake --preset windows-release
cmake --build --preset windows-release
ctest --preset windows-release
```

## 从桌面构建安装不同组件

桌面预设构建一次后，可分别安装无界面版和完整桌面版。`Headless` 包含核心、CLI、Windows 后台、依赖库、文档与 Skill，`Desktop` 追加 Qt 程序和运行库。不指定组件时安装两者。

```powershell
cmake --install build/windows-desktop --prefix build/stage-headless --component Headless
cmake --install build/windows-desktop --prefix build/stage-desktop
```

Linux 和 macOS 使用对应桌面预设的构建目录。两种安装复用同一批核心和 CLI 二进制，无界面目录不包含 Qt。Linux 和 macOS 的桌面开发安装仍需保留 vcpkg 安装树。

## 持续集成

CI 默认验证 Windows 和 Linux。每次推送或提交 PR 时，两端各构建一次桌面预设并检查两种安装结果。每周单独验证无 Qt 构建。

手动运行工作流时，勾选 `macos` 可额外验证 macOS ARM64。勾选 `headless` 时，所有选中的平台只验证无 Qt 构建。未勾选 `headless` 时会验证桌面构建，并生成和验收 Windows 候选包。

具体任务见[构建工作流](../../.github/workflows/build.yml)。候选包生成、系统验证与更新规则见[构建和发行](../design/17-build-release.md)。
