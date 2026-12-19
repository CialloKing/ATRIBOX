#include "application/library.hpp"

#include "core/path.hpp"
#include "database/database.hpp"

#include <algorithm>
#include <chrono>
#include <thread>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace atri
{
namespace
{
namespace fs = std::filesystem;

void CheckLocalDatabase(const fs::path& file)
{
    if (file.empty() || file.filename().empty())
    {
        throw Error(2, "INVALID_DATABASE_PATH", "必须指定本地数据库文件");
    }
#ifdef _WIN32
    // WAL 的共享状态要求所有打开数据库的进程位于同一主机。
    const auto isRemote = [](const fs::path& path)
    {
        return path.native().starts_with(L"\\\\") || GetDriveTypeW(path.root_path().c_str()) == DRIVE_REMOTE;
    };
    if (isRemote(fs::absolute(file)) || isRemote(fs::weakly_canonical(file)))
    {
        throw Error(2, "REMOTE_DATABASE", "活动数据库需要本地目录，网络共享请作为同步目标");
    }
#endif
}

Database OpenLibrary(const fs::path& file, Access access)
{
    using namespace std::chrono_literals;
    // 并发首次切换 WAL 时，SQLite 可能不调用 busy handler 就返回 BUSY。
    // 只在执行用户操作前重开连接，防止重放已经提交的写入。
    const auto start = std::chrono::steady_clock::now();
    for (auto delay = 10ms;; delay *= 2)
    {
        try
        {
            return Database(file, access);
        }
        catch (const Error& error)
        {
            if (!error.retryable || delay > 160ms || std::chrono::steady_clock::now() - start > 500ms)
            {
                throw;
            }
            std::this_thread::sleep_for(delay);
        }
    }
}

template <typename Operation>
auto Invoke(const fs::path& file, Access access, Operation operation)
    -> Result<std::invoke_result_t<Operation, Database&>>
{
    try
    {
        CheckLocalDatabase(file);
        // 预览和查询空档案不应创建任何文件。只有首次登记才拥有建库权限。
        if (access != Access::Create && !fs::exists(file))
        {
            if constexpr (std::is_same_v<std::invoke_result_t<Operation, Database&>, Games>)
            {
                return Games();
            }
            return Error(3, "GAME_NOT_FOUND", "找不到该作品");
        }
        auto db = OpenLibrary(file, access);
        return operation(db);
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "FILE_ACCESS_FAILED", "无法访问文件或目录");
    }
}

std::string RequireText(const std::string& value)
{
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos || value.find('\0') != std::string::npos)
    {
        throw Error(2, "INVALID_TEXT", "字段不能为空或包含空字符");
    }
    return value.substr(start, value.find_last_not_of(" \t\r\n") - start + 1);
}

bool ValidStatus(const std::string& status)
{
    return status == "unplayed" || status == "wishlist" || status == "playing" || status == "completed" ||
           status == "paused" || status == "dropped";
}

std::string PathKey(const fs::path& path)
{
#ifdef _WIN32
    // 把同一程序在 Windows 下的不同大小写写法视为一个安装实例。
    auto value = path.native();
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.c_str(), static_cast<int>(value.size()),
                       value.data(), static_cast<int>(value.size()), nullptr, nullptr, 0))
    {
        throw Error(9, "INVALID_PATH", "无法规范化程序路径");
    }
    return Utf8(value);
#else
    return Utf8(path);
#endif
}

Games ReadGames(Database& db, const std::string& id, const std::string& query, const std::string& status)
{
    // 一次查询同时读取安装关系，避免在遍历时看到其他进程提交的中间版本。
    auto rows = db.Prepare(R"sql(
        SELECT g.id,g.title,g.status,g.revision,g.created_at,g.updated_at,
               e.id,e.name,i.id,i.device_id,i.executable
          FROM games g
          LEFT JOIN editions e ON e.game_id = g.id
          LEFT JOIN installations i ON i.edition_id = e.id
         WHERE g.deleted_at IS NULL AND (?1='' OR g.id=?1)
           AND (?2='' OR instr(lower(g.title),lower(?2)) > 0)
           AND (?3='' OR g.status=?3)
         ORDER BY g.title COLLATE NOCASE,g.id,e.id,i.id
    )sql");
    rows.Bind(1, id);
    rows.Bind(2, query);
    rows.Bind(3, status);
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
            editions.back().installations.emplace_back(rows.Text(8), rows.Text(9), rows.Text(10));
        }
    }
    return games;
}

Game Find(Database& db, const std::string& id, std::optional<std::int64_t> expected = std::nullopt)
{
    auto matches = ReadGames(db, RequireText(id), "", "");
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

void RegisterProgram(Database& db, const std::string& editionId, const fs::path& program)
{
    const auto key = PathKey(program);
    auto conflict = db.Prepare("SELECT 1 FROM installations WHERE path_key=?");
    conflict.Bind(1, key);
    if (conflict.Step())
    {
        throw Error(7, "INSTALLATION_EXISTS", "该程序已经登记");
    }
    auto insert = db.Prepare("INSERT INTO installations(id,edition_id,device_id,executable,path_key) "
                             "VALUES(?,?,(SELECT id FROM devices LIMIT 1),?,?)");
    insert.Bind(1, NewId());
    insert.Bind(2, editionId);
    insert.Bind(3, Utf8(program));
    insert.Bind(4, key);
    insert.Step();
}
} // namespace

Library::Library(fs::path file) : file_(std::move(file))
{
}

Result<Game> Library::Add(std::string title, std::string edition, const fs::path& executable) const
{
    return Invoke(file_, Access::Create,
                  [&](Database& db)
                  {
                      const auto name = RequireText(title);
                      const auto editionName = RequireText(edition);
                      const auto program = executable.empty() ? fs::path() : ProgramPath(executable);

                      Transaction transaction(db);
                      const auto id = NewId();
                      auto game = db.Prepare("INSERT INTO games(id,title) VALUES(?,?)");
                      game.Bind(1, id);
                      game.Bind(2, name);
                      game.Step();

                      const auto editionId = AddEdition(db, id, editionName);
                      if (!program.empty())
                      {
                          RegisterProgram(db, editionId, program);
                      }
                      auto result = Find(db, id);
                      transaction.Commit();
                      return result;
                  });
}

Result<Game> Library::Install(const std::string& id, const std::string& edition, const fs::path& executable,
                              std::optional<std::int64_t> expected_revision) const
{
    return Invoke(file_, Access::Write,
                  [&](Database& db)
                  {
                      const auto program = ProgramPath(executable);
                      const auto name = RequireText(edition);
                      Transaction transaction(db);
                      const auto game = Find(db, id, expected_revision);
                      // 版本名只在本作品内唯一。登记失败时连同新版本一起回滚。
                      const auto found = std::ranges::find(game.editions, name, &Edition::name);
                      const auto editionId =
                          found == game.editions.end() ? AddEdition(db, game.id, name) : found->id;
                      RegisterProgram(db, editionId, program);
                      auto update = db.Prepare("UPDATE games SET revision=revision+1,"
                                               "updated_at=strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id=?");
                      update.Bind(1, game.id);
                      update.Step();
                      auto result = Find(db, game.id);
                      transaction.Commit();
                      return result;
                  });
}

Result<Games> Library::List(const std::string& query, const std::string& status) const
{
    if (!status.empty() && !ValidStatus(status))
    {
        return Error(2, "INVALID_STATUS", "未知的游玩状态");
    }
    return Invoke(file_, Access::Read,
                  [&](Database& db)
                  {
                      return ReadGames(db, "", query, status);
                  });
}

Result<Game> Library::Show(const std::string& id, std::optional<std::int64_t> expected_revision) const
{
    return Invoke(file_, Access::Read,
                  [&](Database& db)
                  {
                      return Find(db, id, expected_revision);
                  });
}

Result<Game> Library::Update(const std::string& id, const GameChanges& changes) const
{
    return Invoke(file_, Access::Write,
                  [&](Database& db)
                  {
                      if (!changes.title && !changes.status)
                      {
                          throw Error(2, "EMPTY_UPDATE", "至少指定一个要修改的字段");
                      }
                      Transaction transaction(db);
                      auto game = Find(db, id, changes.expected_revision);
                      const auto name = RequireText(changes.title.value_or(game.title));
                      const auto status = changes.status.value_or(game.status);
                      if (!ValidStatus(status))
                      {
                          throw Error(2, "INVALID_STATUS", "未知的游玩状态");
                      }
                      if (game.title != name || game.status != status)
                      {
                          auto update =
                              db.Prepare("UPDATE games SET title=?,status=?,revision=revision+1,"
                                         "updated_at=strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id=?");
                          update.Bind(1, name);
                          update.Bind(2, status);
                          update.Bind(3, game.id);
                          update.Step();
                          game = Find(db, game.id);
                      }
                      transaction.Commit();
                      return game;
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
            auto detach = db.Prepare("DELETE FROM installations WHERE edition_id IN "
                                     "(SELECT id FROM editions WHERE game_id=?)");
            detach.Bind(1, game.id);
            detach.Step();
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
