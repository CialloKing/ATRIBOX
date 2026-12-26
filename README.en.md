# ATRIBOX

A local-first visual novel manager. Each title can have several editions and device-specific installations.

[中文](README.md) · [Product specification](docs/spec.md) · [Roadmap](ROADMAP.md)

**macOS**　Limited capacity on GitHub’s hosted macOS ARM64 runners has caused jobs to time out in the queue. macOS CI runs only when you select `macos` in a manual workflow run. Official macOS binary releases remain on hold. Apple Silicon users can [build from source](README.md#linux-和-macos-桌面) with `macos-desktop` for the desktop app or `macos-release` for the headless edition.

The desktop app and CLI share one offline catalog. Scan a selected folder or Steam library, review candidates, and register editions and installations. You can relocate programs without losing installation IDs. On Windows the background process tracks playtime, watches selected folders and backs up confirmed save locations on exit. Use `daemon start` to track games launched outside ATRIBOX. Review changes before restoring a snapshot. You can resume or roll back an interrupted restore.

Drop a game folder, `.exe` or Windows `.lnk` onto the home screen, library or **Add game** window. Each dropped folder represents one game. ATRIBOX hides maintenance tools and preselects a program when the choice is clear. You can change it or select **Show all programs** to review hidden tools. If the choice is ambiguous, pick a program by its relative path.

Click **Add game** or press Ctrl+N. Use the adjacent menu to choose a program or folder, scan a library, import Steam games or add a game manually. The sidebar opens Home, Library, Stats, Sync center and Settings in the main window. Open **More** for commands, refresh or metadata updates.

To import a library, open **Add game → Scan library**, choose or drop a library folder in **Scan and import**, then click **Scan**. Review or change the suggested program in **Game executable**. Rows marked **Choose program** need a selection before matching or importing. To include folders with only maintenance tools, check **Show all programs** and scan again. Use **Needs review** to focus on unresolved rows. **Import reviewed** includes confirmed matches and explicit local-only choices. It skips registered and unresolved entries.

ATRIBOX detects the title and edition, then searches Bangumi by default. For offline use, choose **Offline** under **Add game → Change match and options** before selecting or dropping a folder or program. The profile remembers the source. You can also use **Add manually** without a program.

For **Mixed search**, select the sites to query. Results arrive independently. Choose **Review links…** to compare IDs and release information, check the entries to link and preview the merged values. The profile remembers the checked sites. Mixed search requires an explicit choice each time.

The first result’s cover and description load automatically. Select another result to change the preview. Review the entry, then choose **Add and link**. You can choose **Add locally** while the search is running. If the local title matches, choose **Link to existing game…**, check the game ID and select or enter an edition. Only **Save** registers the program. You can also add the game separately.

The preview keeps English originals. For Japanese originals, it prefers a Chinese translation, then an English title, then the original. You can edit the title and edition independently. Changing the result, search term or source preserves your title edits.

Open **Home** to see the visible game count and play time for today, this week and all time, continue playing, browse recently played or added games, or use **Pick a game** to open a random visible game’s details. **Continue playing** uses the last known local installation. If several installations are possible, you can choose one.

In **Library**, sort by title, date added, last played, play time or release date. Covers, List and Split remember their sort fields and directions independently. Switching views keeps the current selection. Ctrl+wheel adjusts the cover size or list row height. Drag the divider in Split to resize the details pane. Change the play status in the details pane. Marking a game as completed requires confirmation. If the program is missing, choose **Repair game path…**. Right-click a game to open its folder.

Use **Favorites** and **Collections…** to organize games into lists. Drag to reorder lists or the games within a list. On the game page, in **My review and notes…**, save a rating from 1 to 10, personal tags and notes for the whole game. Refreshing site metadata leaves these entries intact.

Search offline by title, alias, pinyin or initials. For example, `xingkong` and `xk` both match 星空. Separate fragments with spaces to find them in order. Characters with multiple pronunciations use a single default reading.

Choose a developer in the sidebar to browse its games offline. The groups follow the current metadata and manual overrides. Click **Library** to leave the group.

Choose **Cover…** in Details to import a local PNG, JPEG or WebP. Preview the aspect ratio, zoom and position, then save. **Reset crop** brings back the whole image. Cropping updates the profile’s `desktop.ini` and leaves the source image and display copy intact.

Press Ctrl+1 for Home and Ctrl+2 for Library. Ctrl+K opens the **Command palette**. Filter by action name or ID, choose with the arrow keys and press Enter. In the game list, Space previews the cover and Esc returns. On Windows, Enter launches the selected installation or switches to the running game.

In any view, use Ctrl-click to toggle games, Shift-click for a range or Ctrl+A for all current results. Select multiple games to change their status, favorites, collection membership or personal tags. Preview the changes before applying them. If some edits fail, select those rows to review and retry them.

Click a cover card to open Overview, Cast, History, Saves, Notes and Screenshots. In List and Split, select a row to update the details pane. Use **Settings → Appearance** to adjust card details, pin favorites or switch back to double-click. **Settings → Home** controls six sections, including recent activity on wide screens.

Click **Play** or the play icon on a cover. Use the arrow beside **Play** to choose an edition or installation. On Windows you can add a launch preset with one argument per line. Review it before first use. **More actions → Create game page shortcut…** opens the game page without launching the game. ATRIBOX blocks repeated requests for the same installation while it starts. Once running, choose **Switch to game** to bring its window to the foreground if Windows allows it.

In **Metadata → Local data**, edits stay in the window when you switch fields or tabs. **Save and lock** saves only the selected field. Use **Cover** to compare images. In **Link sources**, search by title or enter an external ID, then preview the entry before linking it. You can link several [sources](docs/design/05-metadata.md) to one game, compare values and lock individual fields. Refreshing metadata preserves locked values and the local cover. **Profile source priority…** lets you preview, reorder or reset field priorities offline.

Choose a source under **Cover preview** to compare its image with the current cover. Switching to a linked site previews its saved cover URL when available. For a new entry, click **Preview** first. **Use this cover** replaces the local image and resets cropping while keeping field locks and source priorities.

- Search Bangumi, VNDB, Steam, CnGal, Kun Galgame / NextMoe, YMGal, Hikarinagi, DLsite or 2DFan. The YMGal API is for noncommercial use only.
- ErogameScape lookups send the query or EGS ID to NextMoe. The Rating field shows the EGS score indexed by NextMoe.
- [TouchGal](https://developer.touchgal.com/) requires a personal API token. In **Settings → External accounts**, choose **Set token** and then **Check token**. Public Bangumi searches work without signing in. To sync your game collection, set a Bangumi token on the same page and choose **Verify and link**. New links are read-only.

Windows Credential Manager shares saved tokens across your profiles. On Linux and macOS, tokens entered in the desktop app last until you quit. You can also supply `ATRIBOX_TOUCHGAL_TOKEN` or `ATRIBOX_BANGUMI_TOKEN` to the relevant process.

On Windows, metadata lookups, cover downloads and sync over Git HTTPS, WebDAV and S3 follow the system proxy and its exceptions. Setting `HTTPS_PROXY` or `ALL_PROXY` overrides the system proxy. Use `NO_PROXY` to connect directly to specific hosts. This applies to manual and background sync. Git keeps any explicit proxy configuration. SSH, SFTP and mounted shares keep their existing connection settings.

Open **Sync center** from the sidebar. Choose a private [Git repository](docs/design/09-git-storage.md), local folder, mounted SMB share, WebDAV, S3 or SFTP target. Use **Test connection** for a read-only check. Select playtime, saves or both, then preview the whole library, selected games, a collection, an edition, an installation, unsynced items or local changes. New desktop targets default to playtime only. **Sync now** applies routine playtime plans for previously synced editions after checking the target. New links, metadata lookups, deletions, conflicts and saves still require review. **Preview sync** always shows the plan. The library shows separate playtime and save states. Windows users can opt into background sync for linked editions.

**History** shows daily runs, failures and retries this year. The target remembers your selection within its policy. Use **More actions → Sync this game…** or **Sync selected…** to limit the scope. Non-Git targets offer a separate **Metadata and screenshots…** preview. For an installed game, open **Sync targets** and preview the selected data directly. Use **Inspect** to match a game manually or get a specific snapshot. To import a game, choose **Restore and import** in Sync center. On the game page, use **Saves → Check remote** to compare snapshots for a linked edition. Download a remote snapshot before restoring it.

For HTTPS on github.com, ATRIBOX prefers GitHub CLI authentication. Use `gh auth status --hostname github.com` to check the active account. If gh is missing or provides no credentials, Git uses its configured helpers. SSH keeps its existing configuration. [Git sync errors](docs/design/16-error-recovery.md#git-同步错误) include a code and a suggested action.

For a viewing device, choose download-only playtime and run `atribox-cli sync run --remote github --modules sessions --selection all --yes` with your configured target name. No installed games, save rules or save keys are required. Encrypted sessions still require their own key. Use `sync status` for offline status and `sync check --remote github --modules sessions` to refresh incoming counts for linked editions.

All targets use protocol v1. Start with a new, empty target. Game and edition identities travel with the selected records. Confirm save compatibility before linking a remote edition. Downloaded snapshots appear in the timeline and leave active game files untouched. Non-Git targets also support `sync push-game` and `sync pull-game` for game files. See the [CLI guide](docs/design/13-cli.md) for encryption and transfer options.

Search **Settings** by option or service name, such as “tray”, “theme” or “GitHub”. Choose English, Simplified Chinese or Japanese in **General**. **Appearance** controls titles and themes. Turn off **Interface animations** or enable performance mode and save to disable transitions. **Profile and privacy** controls cover blur, hidden games and screenshots. Find metadata language under **Metadata**, devices under **Advanced** and database backups under **Sync and backup**. The main and secondary titles have separate language preferences. Record routes and notes, link a snapshot, or enable Ctrl+Alt+F9 to capture the foreground game on Windows.

Open **Stats** to explore daily playtime, rankings and recent sessions over 7, 30 or 90 days. Hover over the annual heatmap or use the arrow keys to inspect a day. **Year details** and exports cover the selected calendar year. Check local disk usage in **Settings → Storage** and measured transfers in **Sync center → Sync history**. The annual report excludes hidden games and any games you check in the exclusion list. Export a PNG, HTML, JSON or CSV file.

Right-click a game and choose **More actions → Hide game**. The first use sets a local passphrase. Unlock hidden games from Settings to manage per-target sync permissions. Local timing and backups continue. Hiding a game leaves existing remote copies and local files intact. Protect the profile directory with OS permissions.

The 1.0.0 candidate includes a [local MCP server](docs/design/14-mcp.md) and an [ATRIBOX Skill](skills/atribox/SKILL.md). Run `atribox-cli --data-dir <directory> mcp serve` over stdio. MCP defaults to read-only local queries. The standalone CLI defaults to owner access. Use a controlled host and [scoped grants](docs/design/15-agent.md) for assistants. Inspect available operations with `agent capabilities --json` and `schema show --operation game.list --json`. Run `version --json` to check the application, database, sync protocol, snapshot, CLI and Agent API versions.

Use a C++20 compiler, CMake 3.25+, Ninja and vcpkg. Set VCPKG_ROOT and use an x64 Visual Studio developer shell on Windows. Configure, build and test with the commands in the [build guide](README.md#构建). The Qt-free presets are `windows-release`, `linux-release` and `macos-release`. All presets use dynamic vcpkg libraries, and the shared `atribox-core` library is reused by the CLI, Windows background process and desktop app. Installed stages collect the required runtime libraries. Update executables and shared libraries together as a matching release. On Ubuntu, run `sudo apt-get install autoconf autoconf-archive automake libtool` first so vcpkg can build libsodium.

When reusing an older static build directory, add `--fresh` to the first configure command to clear cached dependency paths.

Each desktop preset can install both editions from one build. The `Headless` component contains the core, CLI, Windows background process, runtime libraries, documentation and Skill. The default install includes the `Desktop` component, which adds the Qt application and its runtime files. Files shared by the two editions are the same binaries. The headless installation contains no Qt. Linux and macOS development desktop installations still require the vcpkg installation tree.

CI runs on Windows and Linux by default. Each push and pull request builds the desktop preset on both platforms and checks both installations. Weekly runs verify the Qt-free builds.

For manual runs, select `macos` to include macOS ARM64. Select `headless` to verify only the Qt-free builds on all selected platforms. Otherwise, CI checks the desktop builds and creates and verifies Windows candidate packages.

For Linux x64 and Apple Silicon, follow the [desktop build steps](README.md#linux-和-macos-桌面) with `linux-desktop` or `macos-desktop`. Launch `ATRIBOX` on Linux or `ATRIBOX.app` on macOS. Keep the vcpkg tree containing Qt 6.12.1 and its plugins in place after development installation. Both platforms support catalog management, play history, direct launch of registered local programs, manual snapshots, export and sync. Scanning still targets Windows games. Shortcut resolution, Steam launches, launch presets, monitoring, automatic backups, window capture, registry access and in-place save restoration require Windows.

On Windows, the optional `windows-desktop` preset builds Qt 6.12.1 and Qt Image Formats from source through the vcpkg desktop feature. See the [desktop build steps](README.md#windows-桌面). Run `ATRIBOX.exe` from the installation directory. Both entry points accept `--data-dir`, and F5 reloads changes made via the CLI.

See the [license](LICENSE) for distribution terms.

Windows x64 candidates include a per-user or machine installer, a portable ZIP and a Qt-free ZIP with the CLI and background process. Setup offers optional shortcuts, PATH integration, sign-in launch, `atribox:` links and folder scanning. The default profile directory is `%LOCALAPPDATA%\ATRIBOX\data`. Uninstall keeps player data. The portable ZIP uses `portable.flag` and `userdata` beside the program. Run `.\update.ps1` to check for updates. Add `-Channel preview` to include previews. Review the candidate before using `-Apply`. Clean-system acceptance and public release are pending.

ATRIBOX requires database format version 1 and a SQLite schema that matches the current definition. Development builds do not migrate older databases. On `UNSUPPORTED_SCHEMA`, keep the original files and pass a new directory with `--data-dir`. See the [database design](docs/design/03-database.md). Use Settings or `atribox-cli database backup --json` for an additional copy. ATRIBOX keeps seven daily, four weekly and three pre-upgrade copies. These contain private records. Keep a separate offline copy of the whole profile and recovery keys. Only the local owner can list, create or [restore database backups](docs/design/16-error-recovery.md). Recovery writes to a new directory and revokes previous assistant and private sync permissions.
