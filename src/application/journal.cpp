#include "application/journal.hpp"
#include "application/store.hpp"
#include "core/content.hpp"

#include <fstream>
#include <set>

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

Json ReadPersonal(Database& db, const Game& game)
{
    Json result;
    result["game_id"] = game.id;
    result["revision"] = game.revision;
    auto review = db.Prepare("SELECT rating,note,comment FROM reviews WHERE game_id=?");
    review.Bind(1, game.id);
    const bool saved = review.Step();
    result["rating"] = saved ? review.Number(0) : 0;
    result["note"] = saved ? review.Text(1) : "";
    result["comment"] = saved ? review.Text(2) : "";
    auto rows = db.Prepare("SELECT tag FROM personal_tags WHERE game_id=? ORDER BY tag");
    rows.Bind(1, game.id);
    auto& tags = result["tags"] = Json::array();
    while (rows.Step())
    {
        tags.push_back(rows.Text(0));
    }
    return result;
}

void CheckSnapshot(Database& db, const std::string& game, const std::string& snapshot)
{
    if (!snapshot.empty())
    {
        auto snap = db.Prepare("SELECT 1 FROM snapshots s JOIN editions e ON s.edition_id=e.id "
                               "WHERE s.id=? AND e.game_id=?");
        snap.Bind(1, snapshot);
        snap.Bind(2, game);
        if (!snap.Step())
        {
            throw Error(3, "SNAPSHOT_NOT_FOUND", "快照须属于同一作品");
        }
    }
}

Json Entries(Database& db, const std::string& game, bool reveal, bool pictures)
{
    Transaction tx(db, Access::Read);
    auto current = storage::Find(db, storage::RequireText(game));
    Json result;
    result["revision"] = current.revision;
    auto& items = result["items"] = Json::array();
    auto rows = db.Prepare(pictures ? "SELECT id,spoiler,created_at,background,bytes,snapshot_id,"
                                      "EXISTS(SELECT 1 FROM snapshots s JOIN editions e ON s.edition_id=e.id "
                                      "WHERE s.id=p.snapshot_id AND e.game_id=p.game_id) "
                                      "FROM screenshots p WHERE game_id=? ORDER BY created_at DESC,rowid DESC"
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
                item["snapshot"] = rows.Text(5);
                item["snapshot_available"] = rows.Number(6) != 0;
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

std::string storage::RequireTag(const std::string& value)
{
    auto tag = storage::RequireText(value);
    if (tag.find_first_of("\r\n") != std::string::npos)
    {
        throw Error(2, "INVALID_TAG", "每行只允许一个个人标签");
    }
    return tag;
}

Result<Journal::Json> Journal::Personal(const std::string& game) const
{
    return storage::Invoke(file_, Access::Read,
                           [&](Database& db)
                           {
                               Transaction tx(db, Access::Read);
                               return ReadPersonal(db, storage::Find(db, game));
                           });
}

Result<Journal::Json> Journal::SetPersonal(const std::string& game, std::int64_t revision,
                                           const Review& review) const
{
    return storage::Invoke(
        file_, Access::Write,
        [&](Database& db)
        {
            if (review.rating < 0 || review.rating > 10 || review.note.size() > 1024 * 1024 ||
                review.note.find('\0') != std::string::npos || review.comment.size() > 1024 * 1024 ||
                review.comment.find('\0') != std::string::npos)
            {
                throw Error(2, "INVALID_REVIEW", "请核对个人评分、短评和笔记长度");
            }
            std::set<std::string> tags;
            for (const auto& value : review.tags)
            {
                tags.insert(storage::RequireTag(value));
            }
            Transaction tx(db);
            auto current = storage::Find(db, game, revision);
            const auto previous = ReadPersonal(db, current);
            if (previous.at("rating") == review.rating && previous.at("note") == review.note &&
                previous.at("comment") == review.comment && previous.at("tags") == Json(tags))
            {
                return previous;
            }
            auto save = db.Prepare("INSERT INTO reviews(game_id,rating,note,comment) VALUES(?,?,?,?) "
                                   "ON CONFLICT(game_id) DO UPDATE SET rating=excluded.rating,"
                                   "note=excluded.note,comment=excluded.comment");
            save.Bind(1, current.id);
            save.Bind(2, review.rating);
            save.Bind(3, review.note);
            save.Bind(4, review.comment);
            save.Step();
            auto clear = db.Prepare("DELETE FROM personal_tags WHERE game_id=?");
            clear.Bind(1, current.id);
            clear.Step();
            for (const auto& tag : tags)
            {
                auto add = db.Prepare("INSERT INTO personal_tags VALUES(?,?)");
                add.Bind(1, current.id);
                add.Bind(2, tag);
                add.Step();
            }
            storage::Touch(db, current.id);
            ++current.revision;
            auto result = ReadPersonal(db, current);
            tx.Commit();
            return result;
        });
}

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
                CheckSnapshot(db, game, route.snapshot);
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

Result<Journal::Json> Journal::Snapshots(const std::string& game) const
{
    return storage::Invoke(file_, Access::Read,
                           [&](Database& db)
                           {
                               Transaction tx(db, Access::Read);
                               storage::Find(db, game);
                               // 图库和路线按作品选择快照，换机后尚未关联本机程序时也能查看。
                               auto rows =
                                   db.Prepare("SELECT s.id,s.created_at,s.name,e.id,e.name FROM snapshots s "
                                              "JOIN editions e ON s.edition_id=e.id WHERE e.game_id=? "
                                              "ORDER BY s.created_at DESC,s.rowid DESC");
                               rows.Bind(1, game);
                               auto result = Json::array();
                               while (rows.Step())
                               {
                                   auto& item = result.emplace_back();
                                   item["id"] = rows.Text(0);
                                   item["created_at"] = rows.Text(1);
                                   item["name"] = rows.Text(2);
                                   item["edition_id"] = rows.Text(3);
                                   item["edition_name"] = rows.Text(4);
                               }
                               return result;
                           });
}

std::filesystem::path Journal::Picture(const std::string& id) const
{
    RequireComponent(id);
    return Below(std::filesystem::canonical(file_).parent_path(), "screenshots/" + id + ".png");
}

Result<Journal::Json> Journal::Capture(const std::string& game, std::string_view png, bool spoiler) const
{
    return storage::Invoke(
        file_, Access::Write,
        [&](Database& db)
        {
            if (!png.starts_with("\x89PNG\r\n\x1a\n") || png.size() > 128 * 1024 * 1024)
            {
                throw Error(2, "INVALID_SCREENSHOT", "仅支持 128 MiB 以内的 PNG 截图");
            }
            const auto id = NewId();
            const auto digest = Digest(png);
            const auto path = Picture(id);
            std::filesystem::create_directories(path.parent_path());
            Transaction tx(db);
            const auto current = storage::Find(db, storage::RequireText(game));
            auto add =
                db.Prepare("INSERT INTO screenshots(id,game_id,spoiler,bytes,digest) VALUES(?,?,?,?,?)");
            add.Bind(1, id);
            add.Bind(2, game);
            add.Bind(3, spoiler);
            add.Bind(4, static_cast<std::int64_t>(png.size()));
            add.Bind(5, digest);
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

namespace
{
Json UpdatePicture(Database& db, const std::string& game, std::int64_t revision, const std::string& id,
                   std::optional<bool> spoiler, std::optional<bool> background,
                   const std::optional<std::string>& snapshot)
{
    Transaction tx(db);
    const auto current = storage::Find(db, storage::RequireText(game), revision);
    auto row = db.Prepare("SELECT spoiler,background,snapshot_id FROM screenshots WHERE id=? AND game_id=?");
    row.Bind(1, id);
    row.Bind(2, game);
    if (!row.Step())
    {
        throw Error(3, "SCREENSHOT_NOT_FOUND", "找不到截图");
    }
    const bool hide = spoiler.value_or(row.Number(0) != 0);
    const bool use = background.value_or(row.Number(1) != 0);
    const auto link = snapshot.value_or(row.Text(2));
    if (hide && use)
    {
        throw Error(2, "SPOILER_BACKGROUND", "剧透截图不能设为背景");
    }
    // 图片和存档可分别取回。只在建立新关联时要求快照已经存在。
    if (link != row.Text(2))
    {
        CheckSnapshot(db, game, link);
    }
    if (use && !row.Number(1))
    {
        auto reset = db.Prepare("UPDATE screenshots SET background=0 WHERE game_id=? AND background=1");
        reset.Bind(1, game);
        reset.Step();
    }
    auto change = db.Prepare("UPDATE screenshots SET spoiler=?,background=?,snapshot_id=? WHERE id=?");
    change.Bind(1, hide);
    change.Bind(2, use);
    change.Bind(3, link);
    change.Bind(4, id);
    change.Step();
    auto result = Changed(db, current, id);
    result["snapshot"] = link;
    tx.Commit();
    return result;
}
} // namespace

Result<Journal::Json> Journal::Mark(const std::string& game, std::int64_t revision, const std::string& id,
                                    bool spoiler, bool background,
                                    const std::optional<std::string>& snapshot) const
{
    return storage::Invoke(file_, Access::Write,
                           [&](Database& db)
                           {
                               return UpdatePicture(db, game, revision, id, spoiler, background, snapshot);
                           });
}

Result<Journal::Json> Journal::Link(const std::string& game, std::int64_t revision, const std::string& id,
                                    const std::string& snapshot) const
{
    return storage::Invoke(file_, Access::Write,
                           [&](Database& db)
                           {
                               return UpdatePicture(db, game, revision, id, std::nullopt, std::nullopt,
                                                    snapshot);
                           });
}
} // namespace atri
