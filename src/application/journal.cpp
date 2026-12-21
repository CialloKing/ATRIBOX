#include "application/journal.hpp"
#include "application/store.hpp"
#include "core/content.hpp"

#include <fstream>

namespace atri
{
namespace
{
using Json = Journal::Json;

Json Changed(Database& db, const Game& game, const std::string& id)
{
    storage::Touch(db, game.id);
    Json result;
    result["game_id"] = game.id;
    result["id"] = id;
    result["revision"] = game.revision + 1;
    return result;
}

Json Entries(Database& db, const std::string& game, bool reveal, bool pictures)
{
    Transaction tx(db, Access::Read);
    auto current = storage::Find(db, storage::RequireText(game));
    Json result;
    result["revision"] = current.revision;
    auto& items = result["items"] = Json::array();
    auto rows = db.Prepare(pictures ? "SELECT id,spoiler,created_at,background,bytes FROM screenshots WHERE "
                                      "game_id=? ORDER BY created_at DESC,rowid DESC"
                                    : "SELECT id,spoiler,name,status,played_on,rating,note,snapshot_id FROM "
                                      "routes WHERE game_id=? ORDER BY rowid");
    rows.Bind(1, game);
    while (rows.Step())
    {
        Json item;
        item["spoiler"] = rows.Number(1) != 0;
        if (!rows.Number(1) || reveal)
        {
            item["id"] = rows.Text(0);
            if (pictures)
            {
                item["created_at"] = rows.Text(2);
                item["background"] = rows.Number(3) != 0;
                item["bytes"] = rows.Number(4);
            }
            else
            {
                item["name"] = rows.Text(2);
                item["status"] = rows.Text(3);
                item["date"] = rows.Text(4);
                item["rating"] = rows.Number(5);
                item["note"] = rows.Text(6);
                item["snapshot"] = rows.Text(7);
            }
        }
        items.push_back(std::move(item));
    }
    return result;
}
} // namespace

Result<Journal::Json> Journal::Routes(const std::string& game, bool reveal) const
{
    return storage::Invoke(file_, Access::Read,
                           [&](Database& db)
                           {
                               return Entries(db, game, reveal, false);
                           });
}

Result<Journal::Json> Journal::Edit(const std::string& game, std::int64_t revision, const Route& route,
                                    bool remove, bool confirmed) const
{
    return storage::Invoke(
        file_, Access::Write,
        [&](Database& db)
        {
            if ((remove || route.status == "completed") && !confirmed)
            {
                throw Error(6, "CONFIRMATION_REQUIRED", "删除路线或标记通关须手动确认");
            }
            Transaction tx(db);
            const auto current = storage::Find(db, storage::RequireText(game), revision);
            const auto id = route.id.empty() ? NewId() : route.id;
            if (!route.id.empty() || remove)
            {
                auto row = db.Prepare("SELECT 1 FROM routes WHERE id=? AND game_id=?");
                row.Bind(1, id);
                row.Bind(2, game);
                if (!row.Step())
                {
                    throw Error(3, "ROUTE_NOT_FOUND", "找不到该路线");
                }
            }
            if (remove)
            {
                auto del = db.Prepare("DELETE FROM routes WHERE id=?");
                del.Bind(1, id);
                del.Step();
            }
            else
            {
                const auto name = storage::RequireText(route.name);
                auto valid =
                    db.Prepare("SELECT ?1 IN ('unplayed','playing','completed','paused','dropped') AND "
                               "(?2='' OR (length(?2)=10 AND date(?2,'+0 days')=?2))");
                valid.Bind(1, route.status);
                valid.Bind(2, route.date);
                if (!valid.Step() || !valid.Number(0) || route.rating < 0 || route.rating > 10)
                {
                    throw Error(2, "INVALID_ROUTE", "请核对路线状态、日期 YYYY-MM-DD 和 0 到 10 的评分");
                }
                if (!route.snapshot.empty())
                {
                    auto snap = db.Prepare("SELECT 1 FROM snapshots s JOIN editions e ON s.edition_id=e.id "
                                           "WHERE s.id=? AND e.game_id=?");
                    snap.Bind(1, route.snapshot);
                    snap.Bind(2, game);
                    if (!snap.Step())
                    {
                        throw Error(3, "SNAPSHOT_NOT_FOUND", "快照须属于同一作品");
                    }
                }
                auto duplicate = db.Prepare("SELECT 1 FROM routes WHERE game_id=? AND name=? AND id<>?");
                duplicate.Bind(1, game);
                duplicate.Bind(2, name);
                duplicate.Bind(3, id);
                if (duplicate.Step())
                {
                    throw Error(7, "ROUTE_EXISTS", "同名路线已存在");
                }
                auto edit = db.Prepare(R"sql(
                INSERT INTO routes(id,game_id,name,status,played_on,rating,note,spoiler,snapshot_id)
                VALUES(?,?,?,?,?,?,?,?,nullif(?,''))
                ON CONFLICT(id) DO UPDATE SET name=excluded.name,status=excluded.status,
                    played_on=excluded.played_on,rating=excluded.rating,note=excluded.note,
                    spoiler=excluded.spoiler,snapshot_id=excluded.snapshot_id
            )sql");
                edit.Bind(1, id);
                edit.Bind(2, game);
                edit.Bind(3, name);
                edit.Bind(4, route.status);
                edit.Bind(5, route.date);
                edit.Bind(6, route.rating);
                edit.Bind(7, route.note);
                edit.Bind(8, route.spoiler);
                edit.Bind(9, route.snapshot);
                edit.Step();
            }
            auto result = Changed(db, current, id);
            tx.Commit();
            return result;
        });
}

Result<Journal::Json> Journal::Gallery(const std::string& game, bool reveal) const
{
    return storage::Invoke(file_, Access::Read,
                           [&](Database& db)
                           {
                               return Entries(db, game, reveal, true);
                           });
}

std::filesystem::path Journal::Picture(const std::string& id) const
{
    RequireComponent(id);
    return Below(std::filesystem::canonical(file_).parent_path(), "screenshots/" + id + ".png");
}

Result<Journal::Json> Journal::Capture(const std::string& game, std::string_view png, bool spoiler) const
{
    return storage::Invoke(file_, Access::Write,
                           [&](Database& db)
                           {
                               if (!png.starts_with("\x89PNG\r\n\x1a\n") || png.size() > 128 * 1024 * 1024)
                               {
                                   throw Error(2, "INVALID_SCREENSHOT", "仅支持 128 MiB 以内的 PNG 截图");
                               }
                               const auto id = NewId();
                               const auto path = Picture(id);
                               std::filesystem::create_directories(path.parent_path());
                               Transaction tx(db);
                               const auto current = storage::Find(db, storage::RequireText(game));
                               auto add = db.Prepare(
                                   "INSERT INTO screenshots(id,game_id,spoiler,bytes) VALUES(?,?,?,?)");
                               add.Bind(1, id);
                               add.Bind(2, game);
                               add.Bind(3, spoiler);
                               add.Bind(4, static_cast<std::int64_t>(png.size()));
                               add.Step();
                               auto result = Changed(db, current, id);
                               try
                               {
                                   std::ofstream out(path, std::ios::binary);
                                   out.write(png.data(), static_cast<std::streamsize>(png.size()));
                                   out.close();
                                   if (!out)
                                   {
                                       throw Error(9, "FILE_ACCESS_FAILED", "无法写入截图");
                                   }
                                   tx.Commit();
                               }
                               catch (...)
                               {
                                   std::error_code ignored;
                                   std::filesystem::remove(path, ignored);
                                   throw;
                               }
                               return result;
                           });
}

Result<Journal::Json> Journal::Mark(const std::string& game, std::int64_t revision, const std::string& id,
                                    bool spoiler, bool background) const
{
    return storage::Invoke(
        file_, Access::Write,
        [&](Database& db)
        {
            if (spoiler && background)
            {
                throw Error(2, "SPOILER_BACKGROUND", "剧透截图不能设为背景");
            }
            Transaction tx(db);
            const auto current = storage::Find(db, storage::RequireText(game), revision);
            if (background)
            {
                auto reset =
                    db.Prepare("UPDATE screenshots SET background=0 WHERE game_id=? AND background=1");
                reset.Bind(1, game);
                reset.Step();
            }
            auto change =
                db.Prepare("UPDATE screenshots SET spoiler=?,background=? WHERE id=? AND game_id=?");
            change.Bind(1, spoiler);
            change.Bind(2, background);
            change.Bind(3, id);
            change.Bind(4, game);
            change.Step();
            if (!db.Changes())
            {
                throw Error(3, "SCREENSHOT_NOT_FOUND", "找不到截图");
            }
            auto result = Changed(db, current, id);
            tx.Commit();
            return result;
        });
}
} // namespace atri
