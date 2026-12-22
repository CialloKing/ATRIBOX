#include "application/sources.hpp"
#include "application/sync_internal.hpp"
#include "sync/library_cover.hpp"

#include <algorithm>

namespace atri
{
namespace
{
using namespace sync;
namespace fs = std::filesystem;

bool Personal(const std::string& field)
{
    return field == "rating" || field == "note" || field.starts_with("tag.");
}

bool Selected(const LibrarySync& request, const std::string& field)
{
    if (field == "cover")
    {
        return request.cover;
    }
    return Personal(field) ? request.personal : request.metadata;
}

void CheckText(const std::string& text, bool note = false)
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

struct LocalLibrary
{
    std::int64_t revision = 0;
    Records values;
    FieldHeads heads;
};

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
        auto fields = db.Prepare("SELECT field,source,value,locked FROM metadata_fields WHERE game_id=?");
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
        else if (field == "rating" || field == "note")
        {
            auto edit =
                db.Prepare(field == "rating" ? "INSERT INTO reviews VALUES(?,?,'') ON CONFLICT(game_id) DO "
                                               "UPDATE SET rating=excluded.rating"
                                             : "INSERT INTO reviews VALUES(?,0,?) ON CONFLICT(game_id) DO "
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

LibraryPlan Plan(TransferStore& store, const LibrarySync& request, const LocalLibrary& local,
                 const std::string& direction, LibraryCover& cover)
{
    LibraryHistory history;
    for (const auto& [field, value] : local.values)
    {
        ValidateField(field, value);
        history.try_emplace(field);
    }
    for (const auto& marker : store.markers)
    {
        if (!marker.starts_with("a6-d-library-"))
        {
            continue;
        }
        const auto batch = store.Manifest(marker);
        if (batch.at("game_id") != request.game)
        {
            continue;
        }
        const auto& fields = batch.at("fields");
        Require(fields.is_object() && !fields.empty());
        for (const auto& [name, event] : fields.items())
        {
            if (Selected(request, name))
            {
                ValidateField(name, event.at("value"));
                if (name == "cover")
                {
                    cover.Add(store, batch);
                }
                history[name].Add(name, event);
            }
        }
    }
    LibraryPlan plan;
    plan.heads = local.heads;
    auto choices = request.choices;
    for (const auto& [field, versions] : history)
    {
        auto choice = choices.extract(field);
        const auto value = local.values.find(field);
        versions.Merge(plan, field, value == local.values.end() ? Json() : value->second,
                       choice.empty() ? "" : choice.mapped(), direction != "download", direction != "upload");
    }
    if (!choices.empty())
    {
        throw Error(2, "INVALID_ARGUMENT", "请只为所选范围内的冲突字段指定版本");
    }
    return plan;
}

Json ExchangeLibrary(Database& db, const LibrarySync& request)
{
    const auto target = Target(db, request.remote, true);
    const auto remote = target.at("id").get<std::string>();
    Require(Identifier(remote));
    if (target.at("kind") == "git")
    {
        throw Error(2, "UNSUPPORTED_OPERATION", "Git 不能传输个人游戏库");
    }
    const auto direction = target.at("options").at("direction").get<std::string>();
    if (direction == "disabled")
    {
        throw Error(5, "ROUTE_DENIED", "此目标已停用");
    }
    save::ScopeLock lock(db.File(), "remote-" + remote);
    if (Target(db, request.remote, true) != target)
    {
        throw Error(7, "REMOTE_CHANGED", "目标配置已变化，请重新预览");
    }
    const auto& game = request.game;
    auto local = ReadLocal(db, request, remote);
    if (!local.revision && (!request.metadata || direction == "upload"))
    {
        throw Error(3, "GAME_NOT_FOUND", "请先选择作品资料，从允许下载的目标登记作品");
    }
    const auto profile = fs::canonical(db.File()).parent_path();
    LibraryCover cover(profile, game, request.cover);
    cover.Read(local.values);
    TransferStore store(profile, target, request.preview);
    Baseline(db, remote, store.markers, false);
    Json state;
    state["policy"] = target.at("policy_state");
    state["repository"] = store.fresh ? "" : store.repository;
    state["markers"] = store.markers;
    state["game"] = game;
    state["revision"] = local.revision;
    state["local"] = local.values;
    state["heads"] = local.heads;
    state["metadata"] = request.metadata;
    state["personal"] = request.personal;
    state["cover"] = request.cover;
    state["choices"] = request.choices;
    const auto token = Digest(state.dump());
    const auto recheck = [&]
    {
        if ((!request.expectedState.empty() && request.expectedState != token) ||
            local.revision != Revision(db, game))
        {
            throw Error(7, "PLAN_CHANGED", "作品、选择或目标已变化，请重新预览");
        }
    };
    recheck();
    const auto plan = Plan(store, request, local, direction, cover);
    CheckIdentities(db, game, plan.download);
    if (!local.revision && !plan.download.contains("title") && !plan.conflicts.contains("title"))
    {
        throw Error(3, "REMOTE_GAME_NOT_FOUND", "目标中未找到该作品的资料");
    }
    Json result;
    result["game_id"] = game;
    result["remote"] = request.remote;
    result["dry_run"] = request.preview;
    result["direction"] = direction;
    result["encrypt"] = target.at("options").at("encrypt");
    result["conflicts"] = plan.conflicts;
    result["download"] = plan.download;
    auto& names = result["upload"] = Json::array();
    for (const auto& [field, event] : plan.upload)
    {
        names.push_back(field);
    }
    if (request.preview)
    {
        Json batch;
        cover.Prepare(store, plan, true, batch);
        result["transfer"] = store.Counts();
        result["sync_state"] = token;
        return result;
    }
    if (!local.revision && !plan.download.contains("title"))
    {
        throw Error(7, "FIELD_CONFLICT", "首次导入前需要选择作品标题");
    }
    recheck();
    Json batch;
    if (!plan.upload.empty())
    {
        batch["game_id"] = game;
        {
            auto device = db.Prepare("SELECT id FROM devices");
            Require(device.Step());
            batch["device_id"] = device.Text(0);
        }
        batch["fields"] = plan.upload;
        store.Initialize();
    }
    cover.Prepare(store, plan, false, batch);
    if (!plan.upload.empty())
    {
        recheck();
        store.Publish("library", std::move(batch));
    }
    Transaction tx(db);
    recheck();
    ApplyFields(db, game, !local.revision, plan.download);
    if (!store.fresh || !plan.upload.empty())
    {
        PinRepository(db, remote, store.repository);
        Baseline(db, remote, store.markers, true);
        auto save = db.Prepare("INSERT INTO library_sync VALUES(?,?,?) ON CONFLICT(remote_id,game_id) "
                               "DO UPDATE SET heads=excluded.heads");
        save.Bind(1, remote);
        save.Bind(2, game);
        save.Bind(3, Json(plan.heads).dump());
        save.Step();
    }
    cover.Apply(tx);
    result["transfer"] = store.Counts();
    result["revision"] = Revision(db, game);
    return result;
}
} // namespace

Result<Sync::Json> Sync::Exchange(const LibrarySync& request) const
{
    if (!sync::Identifier(request.game) || (!request.personal && !request.metadata && !request.cover))
    {
        return Error(2, "INVALID_ARGUMENT", "请指定作品 ID 和要同步的资料范围");
    }
    if (request.preview == request.confirmed || (request.confirmed && request.expectedState.empty()))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先预览，再附上本次 sync_state 确认资料同步");
    }
    return storage::Invoke(file_, request.preview ? Access::Read : Access::Write,
                           [&](Database& db)
                           {
                               try
                               {
                                   return ExchangeLibrary(db, request);
                               }
                               catch (const Json::exception&)
                               {
                                   throw Error(11, "INVALID_REPOSITORY", "个人资料批次或记录格式无效");
                               }
                           });
}
} // namespace atri
