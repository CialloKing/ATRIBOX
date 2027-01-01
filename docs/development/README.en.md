# Building ATRIBOX

[中文](README.md) · [Design documents](../design/README.md) · [Roadmap](../../ROADMAP.md)

Use a C++20 compiler, CMake 3.25+, Ninja and vcpkg. Set VCPKG_ROOT and use an x64 Visual Studio developer shell on Windows. Configure, build and test with the commands in the [build guide](README.md#构建). The Qt-free presets are `windows-release`, `linux-release` and `macos-release`. All presets use dynamic vcpkg libraries, and the shared `atribox-core` library is reused by the CLI, Windows background process and desktop app. Installed stages collect the required runtime libraries. Update executables and shared libraries together as a matching release. On Ubuntu, run `sudo apt-get install autoconf autoconf-archive automake libtool` first so vcpkg can build libsodium.

When reusing an older static build directory, add `--fresh` to the first configure command to clear cached dependency paths.

Build the optional [Qt widget gallery](../../apps/desktop/components/README.md) with `cmake --build --preset windows-desktop --target atribox-widget-gallery` to preview themes and controls or export PNGs without opening a player profile.

## Windows x64

Run these commands in a Visual Studio x64 developer shell from the repository root. The last command opens an isolated profile.

```powershell
cmake --preset windows-desktop
cmake --build --preset windows-desktop
ctest --preset windows-desktop
cmake --install build/windows-desktop --prefix build/stage-desktop
$demo = Join-Path $env:TEMP ('atribox-demo-' + [guid]::NewGuid())
& .\build\stage-desktop\ATRIBOX.exe --data-dir $demo
```

On Windows, the optional `windows-desktop` preset builds Qt 6.12.1 and Qt Image Formats from source through the vcpkg desktop feature. See the [desktop build steps](README.md#windows-桌面). For local development, run `build\windows-desktop\ATRIBOX.exe` directly after building. The build deploys the Windows platform plugin and JPEG and WebP dependencies without requiring `QT_PLUGIN_PATH`. Use the installation directory for distribution. Both entry points accept `--data-dir`, and F5 reloads changes made via the CLI.

## Linux and macOS

For Linux x64 and Apple Silicon, follow the [desktop build steps](README.md#linux-和-macos-桌面) with `linux-desktop` or `macos-desktop`. Launch `ATRIBOX` on Linux or `ATRIBOX.app` on macOS. Keep the vcpkg tree containing Qt 6.12.1 and its plugins in place after development installation. Both platforms support catalog management, play history, direct launch of registered local programs, manual snapshots, export and sync. Scanning still targets Windows games. Shortcut resolution, Steam launches, launch presets, monitoring, automatic backups, window capture, registry access and in-place save restoration require Windows.

## Components and CI

Each desktop preset can install both editions from one build. The `Headless` component contains the core, CLI, Windows background process, runtime libraries, documentation and Skill. The default install includes the `Desktop` component, which adds the Qt application and its runtime files. Files shared by the two editions are the same binaries. The headless installation contains no Qt. Linux and macOS development desktop installations still require the vcpkg installation tree.

CI runs on Windows and Linux by default. Each push and pull request builds the desktop preset on both platforms and checks both installations. Weekly runs verify the Qt-free builds.

For manual runs, select `macos` to include macOS ARM64. Select `headless` to verify only the Qt-free builds on all selected platforms. Otherwise, CI checks the desktop builds and creates and verifies Windows candidate packages.

## CLI and MCP

The CLI distribution includes a [local MCP server](../design/14-mcp.md) and an [ATRIBOX Skill](../../skills/atribox/SKILL.md). Run `atribox-cli --data-dir <directory> mcp serve` over stdio. MCP defaults to read-only local queries. The standalone CLI defaults to owner access. Use a controlled host and [scoped grants](../design/15-agent.md) for assistants. Inspect available operations with `agent capabilities --json` and `schema show --operation game.list --json`. Run `version --json` to check the application, database, sync protocol, snapshot, CLI and Agent API versions.
