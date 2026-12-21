# AtriBox

A local-first visual novel manager. Each title can have several editions and device-specific installations.

[中文](README.md) · [Product specification](docs/spec.md) · [Roadmap](ROADMAP.md)

The desktop app and CLI share one offline catalog. Scan a selected folder or Steam library, review candidates, and register editions and installations. You can also look up public entries on Bangumi, VNDB and Steam, lock individual fields, and relocate programs without losing installation IDs. On Windows the background process tracks playtime, watches selected folders and backs up confirmed save locations on exit. Use `daemon start` to track games launched outside AtriBox. Review changes before restoring a snapshot. You can resume or roll back an interrupted restore.

Use a separate private [Git data repository](docs/design/09-git-storage.md) to sync completed sessions and snapshots manually. Check the remote edition ID when linking another device. Downloads appear in the timeline and leave active game files untouched. You can also use a private local folder, mounted SMB share, WebDAV, S3 or SFTP. These targets support optional client-side encryption. Use `sync push-game` separately to back up game files after reviewing the exclusions. Use `sync pull-game` to export a verified batch into a new folder. See the [CLI guide](docs/design/13-cli.md) for key management and transfer options.

Choose English, Simplified Chinese or Japanese in Settings. The main and secondary titles have separate language preferences. Record routes and notes, link a snapshot, or enable Ctrl+Alt+F9 to capture the foreground game on Windows. The annual report excludes hidden games and any games you check in the exclusion list. Export a PNG, HTML, JSON or CSV file.

Hide a game from the context menu. The first use sets a local passphrase. Unlock hidden games from Settings to manage per-target sync permissions. Local timing and backups continue. Hiding a game leaves existing remote copies and local files intact. Protect the profile directory with OS permissions.

Version 0.9.0 includes a [local MCP server](docs/design/14-mcp.md) and an [AtriBox Skill](skills/atribox/SKILL.md). Run `atribox-cli --data-dir <directory> mcp serve` over stdio. MCP defaults to read-only local queries. The standalone CLI defaults to owner access. Use a controlled host and [scoped grants](docs/design/15-agent.md) for assistants. Inspect available operations with `agent capabilities --json` and `schema show --operation game.list --json`. Use a fresh directory for development schema v11.

Use a C++20 compiler, CMake 3.25+, Ninja and vcpkg. Set VCPKG_ROOT and use an x64 Visual Studio developer shell on Windows. Configure, build and test with the commands in the [build guide](README.md#构建). Choose the linux-release preset on Linux.

On Windows, the optional `windows-desktop` preset needs Qt 6.12.0 MSVC x64. See the [desktop build steps](README.md#windows-桌面). Run `AtriBox.exe` from the installation directory. Both entry points accept `--data-dir`, and F5 reloads changes made via the CLI.

See the [license](LICENSE) for distribution terms.

Development builds require the current database schema. Use a new directory with `--data-dir` if you see `UNSUPPORTED_SCHEMA`. The original database is left untouched.
