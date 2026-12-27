#include "application/library.hpp"
#include "application/launch.hpp"
#include "application/save_internal.hpp"
#include "application/steam_manifest.hpp"

#include "application/store.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <span>
#include <unordered_map>
#include <utility>

namespace atri
{
bool Library::ValidStatus(std::string_view status)
{
    return status == "unplayed" || status == "wishlist" || status == "playing" || status == "completed" ||
           status == "paused" || status == "dropped";
}

namespace storage
{
namespace fs = std::filesystem;

Games ReadGames(Database& db, const std::string& id, const std::string& status, bool groupStatus = false)
{
    // 一次查询同时读取安装关系，避免在遍历时看到其他进程提交的中间版本。
    // 桌面按游玩进度显示和筛选。同步、站点收藏和精确查询仍能读到原值。
    auto rows = db.Prepare(R"sql(
        SELECT g.id,g.title,
               CASE WHEN ?3 AND g.status='wishlist' THEN 'unplayed'
                    WHEN ?3 AND g.status IN ('paused','dropped') THEN 'playing'
                    ELSE g.status END AS play_status,
               g.revision,g.created_at,g.updated_at,
               e.id,e.name,i.id,i.device_id,i.executable,s.app_id
          FROM accessible_games g
          LEFT JOIN editions e ON e.game_id = g.id
          LEFT JOIN local_installations i ON i.edition_id=e.id
          LEFT JOIN steam_apps s ON s.installation_id = i.id
         WHERE g.deleted_at IS NULL AND (?1='' OR g.id=?1)
           AND (?2='' OR play_status=?2)
         ORDER BY g.title COLLATE NOCASE,g.id,e.id,i.id
    )sql");
    rows.Bind(1, id);
    rows.Bind(2, status);
    rows.Bind(3, groupStatus ? 1 : 0);
    Games games;
    while (rows.Step())
    {
        if (games.empty() || games.back().id != rows.Text(0))
        {
            auto& game = games.emplace_back();
            game.id = rows.Text(0);
            game.title = rows.Text(1);
            game.status = rows.Text(2);
            game.revision = rows.Number(3);
            game.created_at = rows.Text(4);
            game.updated_at = rows.Text(5);
        }
        auto& editions = games.back().editions;
        const auto editionId = rows.Text(6);
        if (editionId.empty())
        {
            continue;
        }
        if (editions.empty() || editions.back().id != editionId)
        {
            auto& edition = editions.emplace_back();
            edition.id = editionId;
            edition.name = rows.Text(7);
        }
        if (!rows.Text(8).empty())
        {
            editions.back().installations.emplace_back(rows.Text(8), rows.Text(9), rows.Text(10),
                                                       rows.Text(11));
        }
    }
    return games;
}

Game Find(Database& db, const std::string& id, std::optional<std::int64_t> expected)
{
    auto matches = ReadGames(db, RequireText(id), "");
    if (matches.empty())
    {
        throw Error(3, "GAME_NOT_FOUND", "找不到该作品");
    }
    if (expected && matches.front().revision != *expected)
    {
        throw Error(7, "REVISION_CONFLICT", "作品已变更，请重新读取并确认");
    }
    return std::move(matches.front());
}

fs::path ProgramPath(const fs::path& executable)
{
    if (!fs::is_regular_file(executable))
    {
        throw Error(3, "EXECUTABLE_NOT_FOUND", "找不到本机游戏程序");
    }
    return fs::canonical(executable);
}

std::string AddEdition(Database& db, const std::string& gameId, const std::string& name)
{
    const auto id = NewId();
    auto version = db.Prepare("INSERT INTO editions(id,game_id,name) VALUES(?,?,?)");
    version.Bind(1, id);
    version.Bind(2, gameId);
    version.Bind(3, name);
    version.Step();
    return id;
}

std::string AvailablePath(Database& db, const fs::path& program, const std::string& exclude = "")
{
    const auto key = PathKey(program);
    auto conflict = db.Prepare("SELECT 1 FROM local_installations WHERE path_key=?1 AND id<>?2 UNION ALL "
                               "SELECT 1 FROM local_programs WHERE path_key=?1 AND installation_id<>?2");
    conflict.Bind(1, key);
    conflict.Bind(2, exclude);
    if (conflict.Step())
    {
        throw Error(7, "INSTALLATION_EXISTS", "该程序已经登记");
    }
    return key;
}

void RegisterProgram(Database& db, const std::string& editionId, const fs::path& program,
                     const std::string& steamAppId, const std::optional<steam::Played>& history)
{
    if (!steamAppId.empty() && program.empty())
    {
        throw Error(2, "INVALID_STEAM_APP", "Steam 安装需要程序路径和有效的 AppID");
    }
    if (program.empty())
    {
        return;
    }
    steam::CheckInstalled(program, steamAppId);
    const auto key = AvailablePath(db, program);
    const auto installationId = NewId();
    auto insert = db.Prepare("INSERT INTO installations(id,edition_id,device_id,executable,path_key) "
                             "VALUES(?,?,(SELECT id FROM current_device LIMIT 1),?,?)");
    insert.Bind(1, installationId);
    insert.Bind(2, editionId);
    insert.Bind(3, Utf8(program));
    insert.Bind(4, key);
    insert.Step();
    if (!steamAppId.empty())
    {
        // 启动权限来自本机安装登记，不能由联网更新的作品资料改变。
        auto steam = db.Prepare("INSERT INTO steam_apps(installation_id,app_id) VALUES(?,?)");
        steam.Bind(1, installationId);
        steam.Bind(2, steamAppId);
        steam.Step();
    }
    if (history)
    {
        // Steam 只有累计值。按作品和 AppID 保存本地历史差额，不伪造会话，也不重复计入本版本已有计时。
        auto record = db.Prepare(R"sql(
            INSERT INTO metadata_fields(game_id,field,source,value)
            SELECT game_id,'steam_playtime',?1,json_object('edition',id,'seconds',
                max(0,?2-(SELECT coalesce(sum(elapsed_ms/1000),0) FROM sessions
                          WHERE edition_id=?3 AND state<>'deleted')))
              FROM editions WHERE id=?3
            ON CONFLICT(game_id,field,source) DO UPDATE SET value=excluded.value
             WHERE json_extract(value,'$.edition')=?3
               AND json_extract(value,'$.seconds')<json_extract(excluded.value,'$.seconds')
        )sql");
        record.Bind(1, history->app);
        record.Bind(2, history->seconds);
        record.Bind(3, editionId);
        record.Step();
    }
}

Statement SteamTimes(Database& db, const std::string& game)
{
    // 单作品查询利用资料主键，不为每次打开详情遍历整个资料库。
    std::string sql = "SELECT game_id,json_extract(value,'$.edition'),json_extract(value,'$.seconds') "
                      "FROM metadata_fields WHERE field='steam_playtime'";
    if (game.empty())
    {
        return db.Prepare(sql.c_str());
    }
    sql += " AND game_id=?";
    auto rows = db.Prepare(sql.c_str());
    rows.Bind(1, game);
    return rows;
}
} // namespace storage

using namespace storage;
namespace fs = std::filesystem;

namespace
{
void ReadActivity(Database& db, std::span<Game> games, const std::string& scope);

Game WithActivity(Database& db, const std::string& id, std::optional<std::int64_t> revision = std::nullopt)
{
    auto game = Find(db, id, revision);
    ReadActivity(db, {&game, 1}, id);
    return game;
}
} // namespace

Library::Library(fs::path file) : file_(std::move(file))
{
}

const fs::path& Library::File() const
{
    return file_;
}

Result<Game> Library::Add(std::string title, std::string edition, const fs::path& executable,
                          const std::string& steamAppId, const std::optional<Subject>& confirmedSubject) const
{
    Subjects subjects;
    if (confirmedSubject)
    {
        subjects.push_back(*confirmedSubject);
    }
    return Add(std::move(title), std::move(edition), executable, steamAppId, subjects);
}

Result<Game> Library::Add(std::string title, std::string edition, const fs::path& executable,
                          const std::string& steamAppId, const Subjects& confirmedSubjects) const
{
    if (const auto error = ValidateSubjects(confirmedSubjects))
    {
        return *error;
    }
    return Invoke(file_, Access::Create,
                  [&](Database& db)
                  {
                      const auto name = RequireText(title);
                      const auto editionName = RequireText(edition);
                      const auto program = executable.empty() ? fs::path() : ProgramPath(executable);
                      const auto history = steam::ReadPlaytime(program, steamAppId);

                      Transaction transaction(db);
                      const auto id = NewId();
                      auto game = db.Prepare("INSERT INTO games(id,title) VALUES(?,?)");
                      game.Bind(1, id);
                      game.Bind(2, name);
                      game.Step();

                      const auto editionId = AddEdition(db, id, editionName);
                      RegisterProgram(db, editionId, program, steamAppId, history);
                      for (const auto& subject : confirmedSubjects)
                      {
                          // 外部 ID 可能已在预览期间被其他作品占用。冲突时连同安装登记一起回滚。
                          StoreSubject(db, id, subject);
                      }
                      auto result = WithActivity(db, id);
                      transaction.Commit();
                      return result;
                  });
}

Result<Game> Library::Install(const std::string& id, const std::string& edition, const fs::path& executable,
                              std::optional<std::int64_t> expected_revision, const std::string& steamAppId,
                              const Subjects& confirmedSubjects) const
{
    if (const auto error = ValidateSubjects(confirmedSubjects))
    {
        return *error;
    }
    return Invoke(file_, Access::Write,
                  [&](Database& db)
                  {
                      const auto program = ProgramPath(executable);
                      const auto name = RequireText(edition);
                      const auto history = steam::ReadPlaytime(program, steamAppId);
                      Transaction transaction(db);
                      const auto game = Find(db, id, expected_revision);
                      // 版本名只在本作品内唯一。登记失败时连同新版本一起回滚。
                      const auto found = std::ranges::find(game.editions, name, &Edition::name);
                      const auto editionId =
                          found == game.editions.end() ? AddEdition(db, game.id, name) : found->id;
                      RegisterProgram(db, editionId, program, steamAppId, history);
                      for (const auto& subject : confirmedSubjects)
                      {
                          StoreSubject(db, game.id, subject);
                      }
                      Touch(db, game.id);
                      auto result = WithActivity(db, game.id);
                      transaction.Commit();
                      return result;
                  });
}

Result<Game> Library::Relocate(const std::string& id, const std::string& installationId,
                               const fs::path& executable, std::int64_t expected_revision, bool preview,
                               bool confirmed) const
{
    if (!preview && !confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请核对新路径后确认重新关联");
    }
    const auto access = preview ? Access::Read : Access::Write;
    return Invoke(file_, access,
                  [&](Database& db)
                  {
                      const auto path = ProgramPath(executable);
                      Transaction transaction(db, access);
                      auto game = Find(db, id, expected_revision);
                      for (auto& version : game.editions)
                      {
                          const auto it =
                              std::ranges::find(version.installations, installationId, &Installation::id);
                          if (it == version.installations.end())
                          {
                              continue;
                          }
                          save::Guard(db, version.id);
                          steam::CheckInstalled(path, it->steam_app_id);
                          const auto key = AvailablePath(db, path, installationId);
                          const bool changed = it->executable != Utf8(path);
                          it->executable = Utf8(path);
                          if (changed && !preview)
                          {
                              auto move =
                                  db.Prepare("UPDATE installations SET executable=?,path_key=? WHERE id=?");
                              move.Bind(1, it->executable);
                              move.Bind(2, key);
                              move.Bind(3, installationId);
                              move.Step();
                              Touch(db, game.id);
                              game = Find(db, game.id);
                          }
                          transaction.Commit();
                          return game;
                      }
                      throw Error(3, "INSTALLATION_NOT_FOUND", "作品没有该安装实例");
                  });
}

namespace
{
void CheckUnlink(Database& db, const Library& library, const std::string& editionId,
                 const std::string& installationId)
{
    save::Guard(db, editionId);
    const auto state = GameState(library, installationId);
    if (const auto* error = std::get_if<Error>(&state))
    {
        throw *error;
    }
    if (std::get<RunState>(state) == RunState::Starting)
    {
        throw Error(10, "GAME_STARTING", "启动交接期间不能解绑");
    }
    auto active = db.Prepare(R"sql(
            SELECT 1 FROM sessions WHERE edition_id=?1 AND state='running'
             AND device_id=(SELECT id FROM current_device)
            UNION ALL SELECT 1 FROM save_rules WHERE installation_id=?2 AND activity<>'idle'
        )sql");
    active.Bind(1, editionId);
    active.Bind(2, installationId);
    if (std::get<RunState>(state) == RunState::Running || active.Step())
    {
        throw Error(10, "GAME_RUNNING", "请等待游戏、会话和自动备份结束后再解绑");
    }
}
} // namespace

void storage::Detach(Database& db, const std::string& game, const std::string& edition,
                     const std::string& installation)
{
    // 外键只清理实例配置，会话解除安装提示，版本和快照仍可在重新登记后使用。
    auto unlink = db.Prepare("DELETE FROM installations WHERE id=? AND edition_id=? AND device_id=(SELECT id "
                             "FROM current_device)");
    unlink.Bind(1, installation);
    unlink.Bind(2, edition);
    unlink.Step();
    Touch(db, game);
}

Result<UnlinkResult> Library::Unlink(const std::string& id, const std::string& installationId,
                                     std::int64_t expected_revision, bool preview, bool confirmed) const
{
    if (!preview && !confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请核对安装实例和将移除的配置后确认解绑");
    }
    const auto access = preview ? Access::Read : Access::Write;
    return Invoke(file_, access,
                  [&](Database& db)
                  {
                      Transaction transaction(db, access);
                      auto game = Find(db, id, expected_revision);
                      std::string editionId;
                      for (auto& edition : game.editions)
                      {
                          auto& items = edition.installations;
                          const auto found = std::ranges::find(items, installationId, &Installation::id);
                          if (found != items.end())
                          {
                              items.erase(found);
                              editionId = edition.id;
                              break;
                          }
                      }
                      if (editionId.empty())
                      {
                          throw Error(3, "INSTALLATION_NOT_FOUND", "作品没有该本机安装实例");
                      }

                      // 与启动和恢复共用版本锁，防止检查后到删除前发生交接或恢复。
                      std::optional<save::ScopeLock> lock;
                      if (!preview)
                      {
                          lock.emplace(file_, editionId);
                      }
                      CheckUnlink(db, *this, editionId, installationId);
                      auto counts = db.Prepare(R"sql(
            SELECT (SELECT count(*) FROM launch_presets WHERE installation_id=?1),
                   (SELECT count(*) FROM tracked_programs WHERE installation_id=?1),
                   (SELECT revision FROM save_rules WHERE installation_id=?1)
        )sql");
                      counts.Bind(1, installationId);
                      counts.Step();
                      UnlinkResult result(std::move(game), editionId, counts.Number(0), counts.Number(1),
                                          counts.Number(2));
                      if (!preview)
                      {
                          Detach(db, result.game.id, editionId, installationId);
                          result.game = Find(db, result.game.id);
                      }
                      transaction.Commit();
                      return result;
                  });
}

namespace
{
void ReadActivity(Database& db, std::span<Game> games, const std::string& scope)
{
    // 先按作品聚合再关联安装实例，避免同一会话被多个程序重复累计。
    auto rows = db.Prepare(R"sql(
        SELECT e.game_id,max(s.started_at),sum(s.elapsed_ms/1000)
          FROM sessions s JOIN editions e ON e.id=s.edition_id JOIN accessible_games g ON g.id=e.game_id
         WHERE s.state<>'deleted' AND g.deleted_at IS NULL AND (?1='' OR g.id=?1)
         GROUP BY e.game_id
    )sql");
    rows.Bind(1, scope);
    std::unordered_map<std::string_view, Game*> byId;
    for (auto& game : games)
    {
        byId.emplace(game.id, &game);
    }
    while (rows.Step())
    {
        if (auto match = byId.find(rows.Text(0)); match != byId.end())
        {
            match->second->last_played = rows.Text(1);
            match->second->play_seconds = rows.Number(2);
        }
    }
    auto imported = SteamTimes(db, scope);
    while (imported.Step())
    {
        if (auto match = byId.find(imported.Text(0)); match != byId.end())
        {
            match->second->play_seconds += imported.Number(2);
        }
    }
}

void OrderGames(Games& games, std::string_view sort)
{
    const bool descending = sort.starts_with('-');
    sort.remove_prefix(descending);
    const auto compare = [&](const Game& a, const Game& b)
    {
        if (sort == "created_at")
        {
            return a.created_at.compare(b.created_at);
        }
        if (sort == "released")
        {
            return a.release_day - b.release_day;
        }
        if (sort == "last_played")
        {
            return a.last_played.compare(b.last_played);
        }
        if (sort == "play_seconds")
        {
            return int(a.play_seconds > b.play_seconds) - int(a.play_seconds < b.play_seconds);
        }
        return sqlite3_stricmp(a.title.c_str(), b.title.c_str());
    };
    const auto missing = [&](const Game& game)
    {
        return (sort == "released" && !game.release_day) ||
               (sort == "last_played" && game.last_played.empty()) ||
               (sort == "play_seconds" && !game.play_seconds && game.last_played.empty());
    };
    std::ranges::sort(games,
                      [&](const Game& a, const Game& b)
                      {
                          if (missing(a) != missing(b))
                          {
                              return missing(b);
                          }
                          const int difference = compare(a, b);
                          return difference == 0 ? a.id < b.id : descending ? difference > 0 : difference < 0;
                      });
}
} // namespace

bool Library::SupportsSort(std::string_view sort)
{
    sort.remove_prefix(sort.starts_with('-'));
    return sort == "title" || sort == "created_at" || sort == "released" || sort == "last_played" ||
           sort == "play_seconds";
}

Result<Games> Library::List(const std::string& query, const std::string& status, const std::string& primary,
                            const std::string& secondary, const LibraryView& view) const
{
    if (view.exact_title && query.find_first_not_of(" \t\r\n") == query.npos)
    {
        return Error(2, "INVALID_QUERY", "请填写要匹配的完整标题或别名");
    }
    if (!SupportsSort(view.sort))
    {
        return Error(2, "INVALID_SORT", "未知的作品排序字段");
    }
    if (!status.empty() && !ValidStatus(status))
    {
        return Error(2, "INVALID_STATUS", "未知的游玩状态");
    }
    try
    {
        CheckFilter(view.filter);
    }
    catch (const Error& error)
    {
        return error;
    }
    return Invoke(file_, Access::Read,
                  [&](Database& db)
                  {
                      Transaction read(db, Access::Read);
                      auto games = ReadGames(db, view.game, status, view.group_play_status);
                      if (!view.developer.empty())
                      {
                          const auto groups = ReadDevelopers(db, view.game);
                          const auto found = groups.find(view.developer);
                          if (found == groups.end())
                          {
                              return Games();
                          }
                          std::erase_if(games,
                                        [&](const Game& game)
                                        {
                                            return !found->second.contains(game.id);
                                        });
                      }
                      const auto& filter = view.filter;
                      const bool byRelease = view.sort.ends_with("released") ||
                                             !filter.released_from.empty() || !filter.released_to.empty();
                      if (view.sort.ends_with("last_played") || view.sort.ends_with("play_seconds") ||
                          view.include_activity || filter.seconds_min || filter.seconds_max)
                      {
                          ReadActivity(db, games, view.game);
                      }
                      if (!primary.empty() || !secondary.empty() || byRelease || view.include_details)
                      {
                          ReadDisplayFields(db, games, primary, secondary, byRelease, view.include_details);
                      }
                      FilterGames(db, games, filter);
                      if (view.sort != "title")
                      {
                          OrderGames(games, view.sort);
                      }
                      if (!query.empty())
                      {
                          SearchGames(db, games, query, view.exact_title);
                      }
                      return games;
                  });
}

Result<std::string> Library::ActivityStamp() const
{
    return Invoke(file_, Access::Read,
                  [](Database& db)
                  {
                      auto row = db.Prepare(R"sql(
            SELECT count(*) || '/' || coalesce(max(updated_at),'') || '/' ||
                coalesce((SELECT max(sequence) FROM events WHERE kind IN ('session.started','session.stopped')
                          AND game_id IN (SELECT id FROM accessible_games WHERE deleted_at IS NULL)),0)
            FROM accessible_games WHERE deleted_at IS NULL
        )sql");
                      row.Step();
                      return row.Text(0);
                  });
}

Result<Game> Library::Show(const std::string& id, std::optional<std::int64_t> expected_revision) const
{
    return Invoke(file_, Access::Read,
                  [&](Database& db)
                  {
                      return WithActivity(db, id, expected_revision);
                  });
}

void storage::MarkPlaying(Database& db, const std::string& edition)
{
    // 桌面启动与后台发现进程可能先后到达。只更新一次，重玩时保留玩家确认的通关记录。
    auto update = db.Prepare(R"sql(
        UPDATE games SET status='playing', revision=revision+1,
               updated_at=strftime('%Y-%m-%dT%H:%M:%fZ','now')
         WHERE id=(SELECT g.id FROM editions e JOIN accessible_games g ON g.id=e.game_id
                    WHERE e.id=? AND g.deleted_at IS NULL)
           AND status NOT IN ('playing','completed')
    )sql");
    update.Bind(1, edition);
    update.Step();
}

void storage::WriteGame(Database& db, const std::string& id, const std::string& title,
                        const std::string& status)
{
    auto update = db.Prepare("UPDATE games SET title=?,status=?,revision=revision+1,"
                             "updated_at=strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id=?");
    update.Bind(1, title);
    update.Bind(2, status);
    update.Bind(3, id);
    update.Step();
}

namespace
{
GameUpdate PrepareUpdate(Database& db, const std::string& id, const GameChanges& changes)
{
    if (!changes.title && !changes.status)
    {
        throw Error(2, "EMPTY_UPDATE", "至少指定一个要修改的字段");
    }
    GameUpdate edit;
    edit.current = Find(db, id, changes.expected_revision);
    edit.title = RequireText(changes.title.value_or(edit.current.title));
    edit.status = changes.status.value_or(edit.current.status);
    if (!Library::ValidStatus(edit.status))
    {
        throw Error(2, "INVALID_STATUS", "未知的游玩状态");
    }
    return edit;
}
} // namespace

Result<GameUpdate> Library::PreviewUpdate(const std::string& id, const GameChanges& changes) const
{
    return Invoke(file_, Access::Read,
                  [&](Database& db)
                  {
                      return PrepareUpdate(db, id, changes);
                  });
}

Result<Game> Library::Update(const std::string& id, const GameChanges& changes) const
{
    return Invoke(file_, Access::Write,
                  [&](Database& db)
                  {
                      // 预览不占用写锁，提交时在同一事务内重查修订并计算实际差异。
                      Transaction transaction(db);
                      auto edit = PrepareUpdate(db, id, changes);
                      auto& game = edit.current;
                      if (game.title != edit.title || game.status != edit.status)
                      {
                          WriteGame(db, game.id, edit.title, edit.status);
                          game = Find(db, game.id);
                      }
                      transaction.Commit();
                      return std::move(edit.current);
                  });
}

Result<Game> Library::Remove(const std::string& id, std::optional<std::int64_t> expected_revision,
                             bool preview, bool confirmed) const
{
    return Invoke(
        file_, preview ? Access::Read : Access::Write,
        [&](Database& db)
        {
            if (preview)
            {
                return Find(db, id, expected_revision);
            }
            if (!confirmed)
            {
                throw Error(6, "CONFIRMATION_REQUIRED", "移出游戏库需要明确确认，磁盘上的文件将保留");
            }
            Transaction transaction(db);
            auto game = Find(db, id, expected_revision);
            // 只解除本机路径的占用，保留版本身份供以后合并游玩记录。
            for (const auto& edition : game.editions)
            {
                save::Guard(db, edition.id);
            }
            // 移出作品会影响整个档案，不能连带解绑另一台设备上的安装实例。
            auto other = db.Prepare("SELECT 1 FROM installations i JOIN editions e ON e.id=i.edition_id "
                                    "WHERE e.game_id=? AND i.device_id<>(SELECT id FROM current_device)");
            other.Bind(1, id);
            if (other.Step())
            {
                throw Error(7, "OTHER_DEVICE_INSTALLATION",
                            "其他设备仍有此作品的安装实例，请先在对应设备解绑");
            }
            auto detach = db.Prepare(
                "DELETE FROM installations WHERE device_id=(SELECT id FROM current_device) AND edition_id IN "
                "(SELECT id FROM editions WHERE game_id=?)");
            detach.Bind(1, game.id);
            detach.Step();
            auto release = db.Prepare("DELETE FROM external_ids WHERE game_id=?");
            release.Bind(1, game.id);
            release.Step();
            auto mark =
                db.Prepare("UPDATE games SET deleted_at=strftime('%Y-%m-%dT%H:%M:%fZ','now'),"
                           "updated_at=strftime('%Y-%m-%dT%H:%M:%fZ','now'),revision=revision+1 WHERE id=?");
            mark.Bind(1, game.id);
            mark.Step();
            transaction.Commit();
            return game;
        });
}
} // namespace atri
