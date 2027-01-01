# ATRIBOX

**A local-first visual novel manager.** Organize your games, find covers, track playtime and keep a save before every important choice.

**[Download for Windows x64](https://github.com/CialloKing/ATRIBOX/releases)** · [Quick start](#quick-start) · [User guide](docs/user/README.en.md) · [简体中文](README.md)

New here? Try the portable ZIP. Upgrading? Read the [preview notes](#installation) first.

![A sample ATRIBOX library showing the cover grid, playtime, status filters and launch controls in the English interface](docs/user/images/library-en.png)

## Features

| Feature | What you can do |
| --- | --- |
| 🎮 Library | Scan a folder or import Steam games. Keep original and translated editions under one title with separate launch programs. |
| 🖼️ Covers and metadata | Preview matches from Hikarinagi, compare Bangumi, VNDB and Steam details, and lock fields you edit. |
| ⏱️ Playtime | Track playtime on Windows, explore a heatmap and export an annual report. |
| 💾 Save backups | Confirm your save paths, back up on exit, and name or lock a snapshot before a route splits. |
| ☁️ Sync | Choose what to share between devices using a private Git repository, a local or shared folder, WebDAV, S3 or SFTP. |
| 🎨 Personalization | Choose a theme, cover size and display language. Set title languages independently of the interface. |

## Installation

Open **Assets** on the [release page](https://github.com/CialloKing/ATRIBOX/releases). Choose a file ending in `-portable.zip` or `-setup.exe` for the Windows desktop app.

- **Portable** — Extract the entire ZIP to a new writable folder. Keep `portable.flag` beside `ATRIBOX.exe`. Your profile lives in `userdata`.
- **Installer** — Install for yourself or all users. Uninstalling keeps your profile.

> **Upgrading to Preview 6?** Close the app and background process. Back up your profile, saves and keys. You can reuse your profile and sync target from Preview 3, 4, or 5. For Preview 1 or 2, keep the old files and start with a new profile and an empty target. [Release notes](CHANGELOG.md)

## Quick start

1. Drop one or more game folders, `.exe` files or Windows shortcuts onto the window. To scan a whole library folder, choose **Add game → Scan library**.
2. Check the program, title and edition. For one game, choose **Add and link** or **Add locally**. For multiple games, review the list and choose **Add checked**.
3. Click **Play**. Use the arrow to choose an edition. Return to **Home** to continue later.
4. Open **Saves**, confirm the locations and check that your first snapshot appears on the timeline.

## FAQ

**Can I stay offline?** Yes. Before adding a game, choose **Add game → Change match and options → Offline**. The default search sends the title to Hikarinagi.

**Moved a game?** Select **More actions → Manage programs → Locate program…** to update the path and keep your history.

**Linux or macOS?** [Build from source](docs/development/README.en.md). Automatic tracking and backups require Windows.

## Community

[Report an issue](https://github.com/CialloKing/ATRIBOX/issues) · [Contributing](CONTRIBUTING.md) · [GNU GPL v3](LICENSE)

All ATRIBOX code is AI-generated.
