# AtriBox

A local-first visual novel manager. Each title can have several editions and device-specific installations.

[中文](README.md) · [Product specification](docs/spec.md) · [Roadmap](ROADMAP.md)

P1 includes a Windows desktop library with local covers, list and detail views. The desktop app and CLI share one offline catalog and can preview and launch registered Windows executables after confirmation. Playtime tracking, save management, sync and MCP are planned. Keep player data separate from the source repository.

Use a C++20 compiler, CMake 3.25+, Ninja and vcpkg. Set VCPKG_ROOT and use an x64 Visual Studio developer shell on Windows. Configure, build and test with the commands in the [build guide](README.md#构建). Choose the linux-release preset on Linux.

On Windows, the optional `windows-desktop` preset needs Qt 6.12.0 MSVC x64. See the [desktop build steps](README.md#windows-桌面). Run `AtriBox.exe` from the installation directory. Both entry points accept `--data-dir`, and F5 reloads changes made via the CLI.

See the [license](LICENSE) for distribution terms.

Development builds require the current database schema. Use a new directory with `--data-dir` if you see `UNSUPPORTED_SCHEMA`. The original database is left untouched.
