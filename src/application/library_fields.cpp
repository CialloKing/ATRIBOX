#include "application/library_fields.hpp"
#include "application/sources.hpp"
#include "application/store.hpp"
#include "core/content.hpp"

#include <algorithm>

namespace atri::sync
{
static bool Personal(const std::string& field)
{
    return field == "rating" || field == "note" || field.starts_with("tag.");
}

bool Selected(const LibrarySync& request, const std::string& field)
{
    if (field == "cover")
    {
        return request.cover;
    }
    if (field.starts_with("screenshot."))
    {
        return request.screenshots;
    }
    return Personal(field) ? request.personal : request.metadata;
}

static void CheckText(const std::string& text, bool note = false)
{
    Require(text.size() <= 1024 * 1024 && text.find('\0') == text.npos &&
            (note || storage::RequireText(text) == text));
    // 本机目录可能被误填到手工资料或笔记中，不通过资料通道携带绝对路径。
    if (text.find('\\') != text.npos || text.starts_with('/') || text.find("file:/") != text.npos ||
        text.find("\n/") != text.npos)
    {
        throw Error(11, "PRIVATE_FILE", "所选资料包含可能的本机路径，请检查字段或笔记");
    }
    for (auto pos = text.find(":/"); pos != text.npos; pos = text.find(":/", pos + 2))
    {
        if (text.substr(pos, 3) != "://")
        {
            throw Error(11, "PRIVATE_FILE", "所选资料包含可能的本机路径，请检查字段或笔记");
        }
    }
}

void ValidateField(const std::string& field, const Json& value)
{
    if (field == "cover")
    {
        Require(ValidDigest(value));
    }
    else if (field.starts_with("screenshot."))
    {
        Require(Identifier(field.substr(11)) && value.is_object() && value.size() == 5 &&
                ValidDigest(value.at("digest")) && Timestamp(value.at("created_at")) &&
                value.at("spoiler").is_boolean() && value.at("bytes").is_number_integer() &&
                value.at("bytes") > 0 && value.at("bytes") <= 128 * 1024 * 1024 &&
                (value.at("snapshot") == "" || Identifier(value.at("snapshot"))));
    }
    else if (field == "title" || field == "note" || field.starts_with("edition."))
    {
        CheckText(value.get_ref<const std::string&>(), field == "note");
        Require(!field.starts_with("edition.") || Identifier(field.substr(8)));
    }
    else if (field == "status")
    {
        Require(Library::ValidStatus(value.get_ref<const std::string&>()));
    }
    else if (field == "rating")
    {
        Require(value.is_number_integer() && value >= 0 && value <= 10);
    }
    else if (field.starts_with("tag."))
    {
        const auto name = field.substr(4);
        Require(value.is_boolean() && storage::RequireTag(name) == name);
        CheckText(name);
    }
    else if (field.starts_with("external."))
    {
        Require(ValidExternalId(field.substr(9), value));
    }
    else
    {
        const auto& fields = MetadataFields();
        Require(field.starts_with("metadata.") &&
                std::ranges::find(fields, field.substr(9)) != fields.end() && value.is_object() &&
                !value.empty());
        static const auto sites = MetadataSources();
        for (const auto& [source, item] : value.items())
        {
            Require(source == "manual" || std::ranges::any_of(sites,
                                                              [&](const auto& site)
                                                              {
                                                                  return source == site.key;
                                                              }));
            Require(item.size() == 2 && item.at("locked").is_boolean() &&
                    (source == "manual" || !item.at("locked").get<bool>()));
            CheckText(item.at("value").get_ref<const std::string&>());
        }
    }
}

std::int64_t Revision(Database& db, const std::string& game)
{
    auto row = db.Prepare("SELECT revision,hidden,deleted_at IS NOT NULL FROM games WHERE id=?");
    row.Bind(1, game);
    const bool exists = row.Step();
    if ((exists && row.Number(1)) || storage::ContainsPrivateData(db, game))
    {
        throw Error(5, "PERMISSION_DENIED", "个人游戏库同步不包含隐藏作品");
    }
    if (exists && row.Number(2))
    {
        throw Error(7, "IDENTITY_CONFLICT", "该作品已从本机移除，不能由同步重新登记");
    }
    return exists ? row.Number(0) : 0;
}

LocalLibrary ReadLocal(Database& db, const LibrarySync& request, const std::string& remote)
{
    Transaction read(db, Access::Read);
    LocalLibrary local;
    const auto& game = request.game;
    local.revision = Revision(db, game);
    if (!local.revision)
    {
        return local;
    }
    auto previous = db.Prepare("SELECT heads FROM library_sync WHERE remote_id=? AND game_id=?");
    previous.Bind(1, remote);
    previous.Bind(2, game);
    if (previous.Step())
    {
        local.heads = Json::parse(previous.Text(0)).get<FieldHeads>();
    }
    auto& values = local.values;
    if (request.screenshots)
    {
        auto shots = db.Prepare(
            "SELECT id,digest,bytes,created_at,spoiler,snapshot_id FROM screenshots WHERE game_id=?");
        shots.Bind(1, game);
        while (shots.Step())
        {
            auto& value = values["screenshot." + shots.Text(0)];
            value["digest"] = shots.Text(1);
            value["bytes"] = shots.Number(2);
            value["created_at"] = shots.Text(3);
            value["spoiler"] = shots.Number(4) != 0;
            value["snapshot"] = shots.Text(5);
        }
    }
    if (request.metadata)
    {
        const auto work = storage::Find(db, game);
        values["title"] = work.title;
        values["status"] = work.status;
        for (const auto& edition : work.editions)
        {
            values["edition." + edition.id] = edition.name;
        }
        auto ids = db.Prepare("SELECT source,external_id FROM external_ids WHERE game_id=?");
        ids.Bind(1, game);
        while (ids.Step())
        {
            values["external." + ids.Text(0)] = ids.Text(1);
        }
        // Steam 历史属于本机游玩数据，不能随公开作品资料传输。
        auto fields = db.Prepare("SELECT field,source,value,locked FROM metadata_fields WHERE game_id=? "
                                 "AND field<>'steam_playtime'");
        fields.Bind(1, game);
        while (fields.Step())
        {
            auto& item = values["metadata." + fields.Text(0)][fields.Text(1)];
            item["value"] = fields.Text(2);
            item["locked"] = fields.Number(3) != 0;
        }
    }
    if (request.personal)
    {
        auto review = db.Prepare("SELECT rating,note FROM reviews WHERE game_id=?");
        review.Bind(1, game);
        if (review.Step())
        {
            // 只收到评分时数据库会给笔记填空值。没有共同版本的空值不能成为新的冲突分支。
            if (review.Number(0) || (local.heads.contains("rating") && !local.heads.at("rating").empty()))
            {
                values["rating"] = review.Number(0);
            }
            if (!review.Text(1).empty() || (local.heads.contains("note") && !local.heads.at("note").empty()))
            {
                values["note"] = review.Text(1);
            }
        }
        // 只有确认过的标签缺失才表示删除，初次接收时的空集不能抹掉远端标签。
        for (const auto& [field, ids] : local.heads)
        {
            if (field.starts_with("tag.") && !ids.empty())
            {
                values[field] = false;
            }
        }
        auto tags = db.Prepare("SELECT tag FROM personal_tags WHERE game_id=?");
        tags.Bind(1, game);
        while (tags.Step())
        {
            values["tag." + tags.Text(0)] = true;
        }
    }
    return local;
}

void CheckIdentities(Database& db, const std::string& game, const Records& changes)
{
    for (const auto& [field, value] : changes)
    {
        if (field.starts_with("screenshot."))
        {
            // 允许先接收图片，不能用同名图片改写内容或引用本机其他作品的快照。
            auto used = db.Prepare("SELECT 1 FROM screenshots WHERE id=?1 AND "
                                   "(game_id<>?2 OR digest<>?3 OR bytes<>?4 OR created_at<>?5) "
                                   "UNION ALL SELECT 1 FROM snapshots s JOIN editions e ON e.id=s.edition_id "
                                   "WHERE s.id=?6 AND e.game_id<>?2");
            used.Bind(1, field.substr(11));
            used.Bind(2, game);
            used.Bind(3, value.at("digest").get<std::string>());
            used.Bind(4, value.at("bytes").get<std::int64_t>());
            used.Bind(5, value.at("created_at").get<std::string>());
            used.Bind(6, value.at("snapshot").get<std::string>());
            if (used.Step())
            {
                throw Error(7, "IDENTITY_CONFLICT", "截图内容或所属作品不符，无法接收该关联");
            }
        }
        if (field.starts_with("external."))
        {
            const auto source = field.substr(9);
            auto used = db.Prepare(
                "SELECT 1 FROM external_ids WHERE source=?1 AND (game_id=?2 OR external_id=?3) "
                "AND NOT (game_id=?2 AND external_id=?3) UNION ALL SELECT 1 FROM steam_apps s "
                "JOIN installations i ON i.id=s.installation_id JOIN editions e ON i.edition_id=e.id "
                "WHERE ?1='steam' AND s.app_id=?3 AND e.game_id<>?2");
            used.Bind(1, source);
            used.Bind(2, game);
            used.Bind(3, value.get<std::string>());
            if (used.Step())
            {
                throw Error(7, "IDENTITY_CONFLICT", "外部 ID 已有关联，不能通过资料同步改绑");
            }
        }
        if (field.starts_with("edition."))
        {
            auto used = db.Prepare("SELECT 1 FROM editions WHERE (id=?1 AND game_id<>?2) OR "
                                   "(id<>?1 AND game_id=?2 AND name=?3)");
            used.Bind(1, field.substr(8));
            used.Bind(2, game);
            used.Bind(3, value.get<std::string>());
            if (used.Step())
            {
                throw Error(7, "IDENTITY_CONFLICT", "版本名或版本 ID 与本机已有记录冲突");
            }
        }
    }
}

void ApplyFields(Database& db, const std::string& game, bool create, const Records& changes)
{
    if (changes.empty())
    {
        return;
    }
    if (create)
    {
        auto add = db.Prepare("INSERT INTO games(id,title) VALUES(?,?)");
        add.Bind(1, game);
        add.Bind(2, changes.at("title").get<std::string>());
        add.Step();
    }
    for (const auto& [field, value] : changes)
    {
        if (field == "title" || field == "status")
        {
            auto edit = db.Prepare(field == "title" ? "UPDATE games SET title=? WHERE id=?"
                                                    : "UPDATE games SET status=? WHERE id=?");
            edit.Bind(1, value.get<std::string>());
            edit.Bind(2, game);
            edit.Step();
        }
        else if (field.starts_with("screenshot."))
        {
            // 背景是设备偏好。远端标记为剧透后必须取消现有背景。
            auto image =
                db.Prepare("INSERT INTO screenshots(id,game_id,digest,bytes,created_at,spoiler,snapshot_id) "
                           "VALUES(?,?,?,?,?,?,?) ON CONFLICT(id) DO UPDATE SET "
                           "spoiler=excluded.spoiler,snapshot_id=excluded.snapshot_id,"
                           "background=CASE WHEN excluded.spoiler THEN 0 ELSE background END");
            image.Bind(1, field.substr(11));
            image.Bind(2, game);
            image.Bind(3, value.at("digest").get<std::string>());
            image.Bind(4, value.at("bytes").get<std::int64_t>());
            image.Bind(5, value.at("created_at").get<std::string>());
            image.Bind(6, value.at("spoiler").get<bool>());
            image.Bind(7, value.at("snapshot").get<std::string>());
            image.Step();
        }
        else if (field.starts_with("edition."))
        {
            const auto id = field.substr(8);
            auto edit =
                db.Prepare("INSERT INTO editions(id,game_id,name) VALUES(?,?,?) "
                           "ON CONFLICT(id) DO UPDATE SET name=excluded.name WHERE game_id=excluded.game_id");
            edit.Bind(1, id);
            edit.Bind(2, game);
            edit.Bind(3, value.get<std::string>());
            const auto before = db.Changes();
            edit.Step();
            if (db.Changes() == before)
            {
                throw Error(7, "IDENTITY_CONFLICT", "版本已属于其他作品");
            }
        }
        else if (field.starts_with("external."))
        {
            storage::StoreSubject(db, game, Subject(field.substr(9), value.get<std::string>()));
        }
        else if (field.starts_with("metadata."))
        {
            // 字段为最小冲突单元，来源原值和手工锁定状态必须作为同一版本落库。
            const auto name = field.substr(9);
            auto reset = db.Prepare("DELETE FROM metadata_fields WHERE game_id=? AND field=?");
            reset.Bind(1, game);
            reset.Bind(2, name);
            reset.Step();
            for (const auto& [source, item] : value.items())
            {
                storage::StoreField(db, game, name, source, item.at("value"), item.at("locked"));
            }
        }
        else if (field.starts_with("tag."))
        {
            auto tag = db.Prepare(value.get<bool>() ? "INSERT OR IGNORE INTO personal_tags VALUES(?,?)"
                                                    : "DELETE FROM personal_tags WHERE game_id=? AND tag=?");
            tag.Bind(1, game);
            tag.Bind(2, field.substr(4));
            tag.Step();
        }
        else if (field == "comment")
        {
            // 短评来自单独确认的收藏导入，不从个人笔记推断，也不改写笔记。
            auto edit = db.Prepare("INSERT INTO reviews(game_id,rating,note,comment) VALUES(?,0,'',?) "
                                   "ON CONFLICT(game_id) DO UPDATE SET comment=excluded.comment");
            edit.Bind(1, game);
            edit.Bind(2, value.get<std::string>());
            edit.Step();
        }
        else if (field == "rating" || field == "note")
        {
            auto edit = db.Prepare(
                field == "rating"
                    ? "INSERT INTO reviews(game_id,rating,note) VALUES(?,?,'') ON CONFLICT(game_id) DO "
                      "UPDATE SET rating=excluded.rating"
                    : "INSERT INTO reviews(game_id,rating,note) VALUES(?,0,?) ON CONFLICT(game_id) DO "
                      "UPDATE SET note=excluded.note");
            edit.Bind(1, game);
            if (field == "rating")
            {
                edit.Bind(2, value.get<std::int64_t>());
            }
            else
            {
                edit.Bind(2, value.get<std::string>());
            }
            edit.Step();
        }
    }
    if (!create)
    {
        storage::Touch(db, game);
    }
}
} // namespace atri::sync
