# ATRIBOX user guide

[Overview](../../README.en.md) · [中文](README.md) · [Downloads](https://github.com/CialloKing/ATRIBOX/releases)

This guide follows the current source tree. Some controls differ in [Preview 3](https://github.com/CialloKing/ATRIBOX/releases/tag/v1.0.0-preview.3).

## Installation and updates

Choose a Windows x64 file from **Assets**. For a first try, extract the entire portable ZIP into a new writable folder. Keep `portable.flag` next to `ATRIBOX.exe` and launch the executable.

**Moving to Preview 6?** Close the desktop app and background process. Back up your profile, game saves and keys. Keep the old binaries and sync target. If you use Preview 3, 4, or 5, you can reuse your profile and sync target. For a portable installation, extract the new ZIP into a separate folder and copy `userdata` from Preview 3, 4, or 5 next to the new executable. Preview 1 and 2 users must start with a new profile and an empty target. All previews report version `1.0.0`, so check the release page manually.

Windows x64 packages include a per-user or machine installer, a portable ZIP and a Qt-free ZIP with the CLI and background process. Setup offers optional shortcuts, PATH integration, sign-in launch, `atribox:` links and folder scanning. The default profile directory is `%LOCALAPPDATA%\ATRIBOX\data`. Uninstall keeps player data. The portable ZIP uses `portable.flag` and `userdata` beside the program. Run `.\update.ps1` to check for updates. Add `-Channel preview` to include previews. Review the candidate before using `-Apply`.

The portable build uses `userdata\temp` beside the executable for Git sync, connection tests and updates. The updater keeps previous program files in `rollback`. Before moving or deleting the application, disable sign-in launch and continuous monitoring if enabled. Once the app, background process and updater have exited, you can clear leftover files in `userdata\temp`. Keep `userdata\objects` and `atri.db` together to preserve save snapshots. Account tokens still use Windows Credential Manager.

## Add games

Click **Add game** or press Ctrl+N. Use the adjacent menu to choose a program or folder, scan a library, import Steam games or add a game manually. The sidebar opens Home, Library, Stats, Sync center and Settings in the main window. Open **More** for commands, refresh or metadata updates.

ATRIBOX detects the title and edition, then searches Hikarinagi by default. It prefers the Chinese game folder name after removing known dates, release tags and translation group labels. If the search returns no results, ATRIBOX tries the next name, up to three distinct names in total. Typing or selecting a search term limits the search to that term. For offline use, choose **Offline** under **Add game → Change match and options** before selecting or dropping a folder or program. The profile remembers the source. You can also use **Add manually** without a program.

Drop a game folder, `.exe` or Windows `.lnk` onto the home screen, library or **Add game** window. Each dropped folder represents one game. By default, ATRIBOX lists only game programs at the top level of that folder. Choose **Show all programs** to see executables in subfolders and possible maintenance tools by their relative paths.

ATRIBOX prefers a unique filename containing `CHS` (case-insensitive), then a unique Chinese filename. It asks you to choose when the result is ambiguous. You can change the selection before adding the game.

Open **Add game → Scan library** and choose or drop a folder. The default depth of 1 includes the root and its immediate subfolders. **Scan and match** looks up new games with a selected executable on the chosen site. Only unique exact matches with consistent details are checked in advance. Review the proposed titles, choose **Use checked links**, then **Import reviewed**. Selecting rows changes the same button to **Import selected** and limits the import to the visible selection. Clear the selection to include all reviewed games, even those hidden by the filter. ATRIBOX fetches missing covers for new games in the background when the approved metadata includes an image.

Use **Scan only** to stay offline. The list prefers cleaned game folder names. Choose a program for unresolved rows. **Show all programs** includes maintenance tools. Use **Needs review** to focus on the remaining games.

Choose **Match pending…** or select rows and choose **Match selected…**. Each game uses the same search order as **Add game**, trying up to three names. An edited title is searched on its own. For multiple sites, select **Choose sites…**, pick the sites and click **Preview online**. A new name is tried only when all selected sites return empty results.

For **Mixed search**, Hikarinagi and VNDB are initially selected. You can change the sites before searching. Results arrive independently. ATRIBOX tries the next name only if every selected site returns no results without an error. Choose **Review links…** to compare IDs and release information, check the entries to link and preview the merged values. The profile remembers the checked sites. Mixed search requires an explicit choice each time.

The first result’s cover and description load automatically. Select another result to change the preview. Review the entry, then choose **Add and link**. You can choose **Add locally** while the search is running. If the local title matches, choose **Link to existing game…**, check the game ID and select or enter an edition. Only **Save** registers the program. You can also add the game separately.

The preview keeps English originals. For Japanese originals, it prefers a Chinese translation, then an English title, then the original. You can edit the title and edition independently. Changing the result, search term or source preserves your title edits.

## Browse your library

Open **Home** to see the visible game count and play time for today, this week and all time, continue playing, browse recently played or added games, or use **Pick a game** to open a random visible game’s details. **Continue playing** uses the last known local installation. If several installations are possible, you can choose one.

In **Library**, sort by title, date added, last played, play time or release date. Covers, List and Split remember their sort fields and directions independently. Switching views keeps the current selection. Ctrl+wheel adjusts the cover size or list row height. Drag the divider in Split to resize the details pane. If the program is missing, choose **Repair game path…**. Right-click a game to open its folder.

The game page and details pane show three buttons. New games start as **Unplayed** and switch to **Playing** on launch. For Steam or external launches, the Windows background process updates the status when it detects the game. Select **Completed** and confirm to mark a game as finished. Playing it again keeps that status.

Use **Favorites** and **Collections…** to organize games into lists. Drag to reorder lists or the games within a list. On the game page, in **My review and notes…**, save a rating from 1 to 10, personal tags and notes for the whole game. Refreshing site metadata leaves these entries intact.

Search offline by title, alias, pinyin or initials. For example, `xingkong` and `xk` both match 星空. Separate fragments with spaces to find them in order. Characters with multiple pronunciations use a single default reading.

Choose a developer in the sidebar to browse its games offline. The groups follow the current metadata and manual overrides. Click **Library** to leave the group.

Choose **Cover…** in Details to import a local PNG, JPEG or WebP. Preview the aspect ratio, zoom and position, then save. **Reset crop** brings back the whole image. Cropping updates the profile’s `desktop.ini` and leaves the source image and display copy intact.

Press Ctrl+1 for Home and Ctrl+2 for Library. Ctrl+K opens the **Command palette**. Filter by action name or ID, choose with the arrow keys and press Enter. In the game list, Space previews the cover and Esc returns. On Windows, Enter launches the selected installation or switches to the running game.

In any view, use Ctrl-click to toggle games, Shift-click for a range or Ctrl+A for all current results. Select multiple games to change their status, favorites, collection membership or personal tags. Preview the changes before applying them. If some edits fail, select those rows to review and retry them.

Click a game to select it in the library. Double-click a cover card, a row in List or Split, or a game on Home to open its game page. In List and Split, selecting a row updates the details pane. Use **Settings → Appearance** to adjust card details or pin favorites. **Settings → Home** controls six sections, including recent activity on wide screens.

## Launch and back up a game

If Windows denies a local game launch or requires elevation, check the executable path. Choose **Retry as administrator** only if you trust that program, then follow the Windows prompt. This applies to one launch. Steam, locale tools and helper programs keep their usual permissions. For presets with custom environment variables, switch to direct launch first. Save monitoring requests permission separately.

Click **Play** or the play icon on a cover. Use the arrow beside **Play** to choose an edition or installation. On Windows you can add a launch preset with one argument per line. Review it before first use. **More actions → Create game page shortcut…** opens the game page without launching the game. ATRIBOX blocks repeated requests for the same installation while it starts. Once running, choose **Switch to game** to bring its window to the foreground if Windows allows it.

On Windows, open **Saves** to check the save paths for the selected installation. If the save monitor requests administrator access, you can decline and still play. To locate files with the monitor, save once in the game and review the changed files. Confirm the rule and make a manual snapshot. Verify the snapshot in the timeline before relying on automatic backups. Close the game before restoring.

## Metadata, covers and accounts

In **Metadata → Local data**, edits stay in the window when you switch fields or tabs. **Save and lock** saves only the selected field. Use **Cover** to compare images. In **Link sources**, search by title or enter an external ID, then preview the entry before linking it. You can link several [sources](../design/05-metadata.md) to one game, compare values and lock individual fields. Refreshing metadata preserves locked values and the local cover. **Profile source priority…** lets you preview, reorder or reset field priorities offline.

Choose a source under **Cover preview** to compare its image with the current cover. Switching to a linked site previews its saved cover URL when available. For a new entry, click **Preview** first. **Use this cover** replaces the local image and resets cropping while keeping field locks and source priorities.

- Search Bangumi, VNDB, Steam, CnGal, Kun Galgame / NextMoe, YMGal, Hikarinagi, DLsite or 2DFan. The YMGal API is for noncommercial use only.
- ErogameScape lookups send the query or EGS ID to NextMoe. The Rating field shows the EGS score indexed by NextMoe.
- [TouchGal](https://developer.touchgal.com/) requires a personal API token. In **Settings → External accounts**, choose **Set token** and then **Check token**. Public Bangumi searches work without signing in. To sync your game collection, set a Bangumi token on the same page and choose **Verify and link**. New links are read-only.

Windows Credential Manager shares saved tokens across your profiles. On Linux and macOS, tokens entered in the desktop app last until you quit. You can also supply `ATRIBOX_TOUCHGAL_TOKEN` or `ATRIBOX_BANGUMI_TOKEN` to the relevant process.

On Windows, metadata lookups, cover downloads and sync over Git HTTPS, WebDAV and S3 follow the system proxy and its exceptions. Setting `HTTPS_PROXY` or `ALL_PROXY` overrides the system proxy. Use `NO_PROXY` to connect directly to specific hosts. This applies to manual and background sync. Git keeps any explicit proxy configuration. SSH, SFTP and mounted shares keep their existing connection settings.

## Sync and restore

Open **Sync center** from the sidebar. Choose a private [Git repository](../design/09-git-storage.md), local folder, mounted SMB share, WebDAV, S3 or SFTP target. Use **Test connection** for a read-only check. Select playtime, saves or both, then preview the whole library, selected games, a collection, an edition, an installation, unsynced items or local changes. New desktop targets default to playtime only. **Sync now** applies routine playtime plans for previously synced editions after checking the target. New links, metadata lookups, deletions, conflicts and saves still require review. **Preview sync** always shows the plan. The library shows separate playtime and save states. Windows users can opt into background sync for linked editions.

**Sync history** shows measured daily uploads, downloads, failures and retries for the selected year. The target remembers your selection within its policy. Use **More actions → Sync this game…** or **Sync selected…** to limit the scope. Non-Git targets offer a separate **Metadata and screenshots…** preview. For an installed game, open **Sync targets** and preview the selected data directly. Use **Inspect** to match a game manually or get a specific snapshot. To import a game, choose **Restore and import** in Sync center. On the game page, use **Saves → Check remote** to compare snapshots for a linked edition. Download a remote snapshot before restoring it.

For HTTPS on github.com, ATRIBOX prefers GitHub CLI authentication. Use `gh auth status --hostname github.com` to check the active account. If gh is missing or provides no credentials, Git uses its configured helpers. SSH keeps its existing configuration. [Git sync errors](../design/16-error-recovery.md#git-同步错误) include a code and a suggested action.

For a viewing device, choose download-only playtime and run `atribox-cli sync run --remote github --modules sessions --selection all --yes` with your configured target name. No installed games, save rules or save keys are required. Encrypted sessions still require their own key. Use `sync status` for offline status and `sync check --remote github --modules sessions` to refresh incoming counts for linked editions.

All targets use protocol v1. Start with a new, empty target. Game and edition identities travel with the selected records. Confirm save compatibility before linking a remote edition. Downloaded snapshots appear in the timeline and leave active game files untouched. Non-Git targets also support `sync push-game` and `sync pull-game` for game files. See the [CLI guide](../design/13-cli.md) for encryption and transfer options.

## Settings, statistics and privacy

Search **Settings** by option or service name, such as “tray”, “theme” or “GitHub”. Choose English, Simplified Chinese or Japanese in **General**. **Appearance** controls titles and themes. Turn off **Interface animations** or enable performance mode and save to disable transitions. **Profile and privacy** controls cover blur, hidden games and screenshots. Find metadata language under **Metadata**, devices under **Advanced** and database backups under **Sync and backup**. The main and secondary titles have separate language preferences. Record routes and notes, link a snapshot, or enable Ctrl+Alt+F9 to capture the foreground game on Windows.

Open **Stats** to explore daily playtime, rankings and recent sessions over 7, 30 or 90 days. Hover over the annual heatmap or use the arrow keys to inspect a day. **Year details** and exports cover the selected calendar year. Check local disk usage in **Settings → Storage** and measured transfers in **Sync center → Sync history**. The annual report excludes hidden games and any games you check in the exclusion list. Export a PNG, HTML, JSON or CSV file.

Right-click a game and choose **More actions → Hide game**. The first use sets a local passphrase. Unlock hidden games from Settings to manage per-target sync permissions. Local timing and backups continue. Hiding a game leaves existing remote copies and local files intact. Protect the profile directory with OS permissions.

## Profiles and recovery

ATRIBOX requires database format version 1 and a SQLite schema that matches the current definition. Development builds do not migrate older databases. On `UNSUPPORTED_SCHEMA`, keep the original files and pass a new directory with `--data-dir`. See the [database design](../design/03-database.md). Use Settings or `atribox-cli database backup --json` for an additional copy. ATRIBOX keeps seven daily, four weekly and three pre-upgrade copies. These contain private records. Keep a separate offline copy of the whole profile and recovery keys. Only the local owner can list, create or [restore database backups](../design/16-error-recovery.md). Recovery writes to a new directory and revokes previous assistant and private sync permissions.

## Building and automation

See [Build instructions and MCP](../development/README.en.md) for the Qt and headless builds, including Linux and macOS.
