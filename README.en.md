# AtriBox

A local-first visual novel manager. Each title can have several editions and device-specific installations.

[中文](README.md) · [Product specification](docs/spec.md) · [Roadmap](ROADMAP.md)

P0 focuses on offline catalog operations through the CLI. Desktop, playtime tracking, save management, remote sync and MCP are later milestones. The source repository is separate from a player's private data repository.

Use a C++20 compiler, CMake 3.25+, Ninja and vcpkg. Set VCPKG_ROOT and use an x64 Visual Studio developer shell on Windows. Configure, build and test with the commands in the [build guide](README.md#构建). Choose the linux-release preset on Linux.

See the [license](LICENSE) for distribution terms.
