# AtriBox

A local-first visual novel manager. Each title can have several editions and device-specific installations.

[中文](README.md) · [Product specification](docs/spec.md) · [Roadmap](ROADMAP.md)

The desktop app and CLI share one offline catalog. Scan a selected folder or Steam library, review candidates, and register editions and installations. You can also look up public entries on Bangumi, VNDB and Steam, lock individual fields, and relocate programs without losing installation IDs. On Windows the background process tracks playtime, watches selected folders and backs up confirmed save locations on exit. Use `daemon start` to track games launched outside AtriBox. Review changes before restoring a snapshot. You can resume or roll back an interrupted restore.

Use a separate private [Git data repository](docs/design/09-git-storage.md) to sync completed sessions and snapshots manually. Check the remote edition ID when linking another device. Downloads appear in the timeline and leave active game files untouched. You can also use a private local folder, mounted SMB share, WebDAV, S3 or SFTP. These targets support optional client-side encryption. Use `sync push-game` separately to back up game files after reviewing the exclusions. Use `sync pull-game` to export a verified batch into a new folder. See the [CLI guide](docs/design/13-cli.md) for key management and transfer options. MCP is planned.

Use a C++20 compiler, CMake 3.25+, Ninja and vcpkg. Set VCPKG_ROOT and use an x64 Visual Studio developer shell on Windows. Configure, build and test with the commands in the [build guide](README.md#构建). Choose the linux-release preset on Linux.

On Windows, the optional `windows-desktop` preset needs Qt 6.12.0 MSVC x64. See the [desktop build steps](README.md#windows-桌面). Run `AtriBox.exe` from the installation directory. Both entry points accept `--data-dir`, and F5 reloads changes made via the CLI.

See the [license](LICENSE) for distribution terms.

Development builds require the current database schema. Use a new directory with `--data-dir` if you see `UNSUPPORTED_SCHEMA`. The original database is left untouched.
