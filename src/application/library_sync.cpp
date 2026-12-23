#include "application/library_fields.hpp"
#include "application/sync_internal.hpp"
#include "sync/library_images.hpp"

#include <algorithm>

namespace atri
{
namespace
{
using namespace sync;
namespace fs = std::filesystem;

std::string TargetId(const Json& target)
{
    const auto id = target.at("id").get<std::string>();
    Require(Identifier(id));
    return id;
}

struct LibraryTarget
{
    Json settings;
    std::string remote, direction;
    fs::path profile;
    save::ScopeLock lock;

    LibraryTarget(Database& db, const std::string& name)
        : settings(Target(db, name, true)), remote(TargetId(settings)),
          direction(settings.at("options").value("direction", "both")),
          profile(fs::canonical(db.File()).parent_path()), lock(db.File(), "remote-" + remote)
    {
        if (settings.at("kind") == "git")
        {
            throw Error(2, "UNSUPPORTED_OPERATION", "Git 不能传输个人游戏库");
        }
        if (direction == "disabled")
        {
            throw Error(5, "ROUTE_DENIED", "此目标已停用");
        }
        if (Target(db, name, true) != settings)
        {
            throw Error(7, "REMOTE_CHANGED", "目标配置已变化，请重新预览");
        }
    }
};

Index SelectedGames(Database& db, const LibrarySync& request)
{
    if (request.collection.empty())
    {
        return {{request.game, ""}};
    }
    auto category = db.Prepare("SELECT 1 FROM collections WHERE id=?");
    category.Bind(1, request.collection);
    if (!category.Step())
    {
        throw Error(3, "COLLECTION_NOT_FOUND", "未找到该本机分类");
    }
    // 在构造预览前排除隐私和已移除作品，不向调用者泄露它们的标题、ID 或数量。
    auto rows = db.Prepare(
        "SELECT g.id,g.title FROM collection_members m JOIN accessible_games g ON g.id=m.game_id "
        "WHERE m.collection_id=? AND g.deleted_at IS NULL AND g.hidden=0 AND g.id NOT IN private_ids "
        "AND g.id NOT IN (SELECT value FROM json_each(?))");
    rows.Bind(1, request.collection);
    rows.Bind(2, Json(request.exclude).dump());
    Index selected;
    while (rows.Step())
    {
        Require(Identifier(rows.Text(0)));
        selected.emplace(rows.Text(0), rows.Text(1));
    }
    return selected;
}

struct LibraryWork
{
    LocalLibrary local;
    LibraryCover cover;
    LibraryScreenshots screenshots;
    Names missing;
    LibraryHistory history;
    LibraryPlan plan;

    LibraryWork(Database& db, const LibraryTarget& target, const LibrarySync& request)
        : local(ReadLocal(db, request, target.remote)), cover(target.profile, request.game, request.cover),
          screenshots(target.profile)
    {
        if (!local.revision && (!request.metadata || target.direction == "upload"))
        {
            throw Error(3, "GAME_NOT_FOUND", "请先选择作品资料，从允许下载的目标登记作品");
        }
        cover.Read(local.values);
        for (const auto& [field, value] : local.values)
        {
            ValidateField(field, value);
            history.try_emplace(field);
        }
        missing = screenshots.Missing(local.values);
    }

    void Merge(const LibrarySync& request, const std::string& direction)
    {
        plan.heads = local.heads;
        auto choices = request.choices;
        for (const auto& [field, versions] : history)
        {
            auto choice = choices.extract(field);
            const auto value = local.values.find(field);
            versions.Merge(plan, field, value == local.values.end() ? Json() : value->second,
                           choice.empty() ? "" : choice.mapped(), direction != "download",
                           direction != "upload");
        }
        if (!choices.empty())
        {
            throw Error(2, "INVALID_ARGUMENT", "请只为所选范围内的冲突字段指定版本");
        }
        if (!local.revision && !plan.download.contains("title") && !plan.conflicts.contains("title"))
        {
            throw Error(3, "REMOTE_GAME_NOT_FOUND", "目标中未找到该作品的资料");
        }
        if (!local.revision && !plan.download.contains("title") && !request.preview)
        {
            throw Error(7, "FIELD_CONFLICT", "首次导入前需要选择作品标题");
        }
        if (direction != "upload")
        {
            screenshots.Repair(plan, local.values, missing);
        }
        history.clear();
    }
};

template <typename Visitor> void VisitLibrary(TransferStore& store, Visitor visit)
{
    for (const auto& marker : store.markers)
    {
        if (marker.starts_with("a6-d-library-"))
        {
            const auto batch = store.Manifest(marker);
            const auto& fields = batch.at("fields");
            Require(fields.is_object() && !fields.empty());
            visit(batch.at("game_id").get<std::string>(), batch);
        }
    }
}

Json LibraryListing(Database& db, const std::string& name)
{
    const LibraryTarget target(db, name);
    if (target.direction == "upload")
    {
        throw Error(5, "ROUTE_DENIED", "目标仅允许上传，不能列出远端资料");
    }
    TransferStore store(target.profile, target.settings, true);
    Baseline(db, target.remote, store.markers, false);
    std::map<std::string, FieldHistory> titles;
    VisitLibrary(store,
                 [&](const std::string& id, const Json& batch)
                 {
                     const auto& fields = batch.at("fields");
                     if (fields.contains("title"))
                     {
                         const auto& event = fields.at("title");
                         ValidateField("title", event.at("value"));
                         titles[id].Add("title", event);
                     }
                 });
    auto items = Json::array();
    auto blocked = db.Prepare("SELECT 1 FROM private_ids WHERE id=?1 UNION ALL "
                              "SELECT 1 FROM games WHERE id=?1 AND deleted_at IS NOT NULL");
    for (const auto& [game, title] : titles)
    {
        blocked.Bind(1, game);
        const bool hidden = blocked.Step();
        blocked.Reset();
        if (hidden)
        {
            continue;
        }
        LibraryPlan plan;
        title.Merge(plan, "title", Json(), "", false, true);
        auto& item = items.emplace_back();
        item["game_id"] = game;
        item["title"] = plan.download.contains("title") ? plan.download.at("title") : Json("");
        item["conflict"] = !plan.conflicts.empty();
    }
    return items;
}

void ApplyWork(Database& db, const LibraryTarget& target, TransferStore& store, const LibrarySync& request,
               LibraryWork& work, bool& initialized)
{
    const auto& game = request.game;
    const auto& plan = work.plan;
    const auto recheck = [&]
    {
        if (work.local.revision != Revision(db, game))
        {
            throw Error(7, "PLAN_CHANGED", "作品已变化，请重新预览");
        }
        if (!request.collection.empty())
        {
            auto member = db.Prepare("SELECT 1 FROM collection_members WHERE collection_id=? AND game_id=?");
            member.Bind(1, request.collection);
            member.Bind(2, game);
            if (!member.Step())
            {
                throw Error(7, "PLAN_CHANGED", "分类成员已变化，请重新预览");
            }
        }
    };
    recheck();
    Json batch;
    if (!plan.upload.empty())
    {
        auto device = db.Prepare("SELECT id FROM current_device");
        Require(device.Step());
        batch["game_id"] = game;
        batch["device_id"] = device.Text(0);
        batch["fields"] = plan.upload;
    }
    if (!initialized && !plan.upload.empty())
    {
        store.Initialize();
        initialized = true;
    }
    work.cover.Prepare(store, plan, false, batch);
    work.screenshots.Download(store, plan);
    work.screenshots.Upload(store, plan, batch);
    std::string marker;
    if (!plan.upload.empty())
    {
        recheck();
        marker = store.Publish("library", std::move(batch));
    }
    Transaction tx(db);
    recheck();
    CheckIdentities(db, game, plan.download);
    ApplyFields(db, game, !work.local.revision, plan.download);
    if (initialized)
    {
        PinRepository(db, target.remote, store.repository);
        if (!marker.empty())
        {
            Baseline(db, target.remote, Names{marker}, true);
        }
        auto save = db.Prepare("INSERT INTO library_sync VALUES(?,?,?) ON CONFLICT(remote_id,game_id) "
                               "DO UPDATE SET heads=excluded.heads");
        save.Bind(1, target.remote);
        save.Bind(2, game);
        save.Bind(3, Json(plan.heads).dump());
        save.Step();
    }
    work.screenshots.Apply(work.cover, tx);
}

Json NamesOf(const Records& fields)
{
    auto result = Json::array();
    for (const auto& [name, value] : fields)
    {
        result.push_back(name);
    }
    return result;
}

Json ExchangeLibrary(Database& db, const LibrarySync& request, const LibraryTarget& target,
                     TransferActivity& activity)
{
    const auto games = SelectedGames(db, request);
    const bool group = !request.collection.empty();
    auto selected = request;
    std::map<std::string, LibraryWork> works;
    Json state;
    state["policy"] = target.settings.at("policy_state");
    state["metadata"] = request.metadata;
    state["personal"] = request.personal;
    state["cover"] = request.cover;
    state["screenshots"] = request.screenshots;
    state["choices"] = request.choices;
    state["collection"] = request.collection;
    state["exclude"] = Names(request.exclude.begin(), request.exclude.end());
    for (const auto& [game, title] : games)
    {
        activity.games.insert(game);
        selected.game = game;
        const auto& work = works.try_emplace(game, db, target, selected).first->second;
        const auto& local = work.local;
        Json entry;
        entry["missing"] = work.missing;
        entry["revision"] = local.revision;
        entry["local"] = local.values;
        entry["heads"] = local.heads;
        state["games"][game] = Digest(entry.dump());
    }
    TransferStore store(target.profile, target.settings, request.preview, &activity);
    Baseline(db, target.remote, store.markers, false);
    state["repository"] = store.fresh ? "" : store.repository;
    state["markers"] = store.markers;
    const auto token = Digest(state.dump());
    if (!request.expectedState.empty() && request.expectedState != token)
    {
        throw Error(7, "PLAN_CHANGED", "作品、分类、选择或目标已变化，请重新预览");
    }
    // 一批只读一遍远端清单。仅选中作品的字段进入合并，分类名和其他成员不会写到目标。
    VisitLibrary(store,
                 [&](const std::string& game, const Json& batch)
                 {
                     if (!works.contains(game))
                     {
                         return;
                     }
                     auto& work = works.at(game);
                     for (const auto& [name, event] : batch.at("fields").items())
                     {
                         if (Selected(request, name))
                         {
                             ValidateField(name, event.at("value"));
                             if (name == "cover")
                             {
                                 work.cover.Add(store, batch);
                             }
                             else if (name.starts_with("screenshot."))
                             {
                                 work.screenshots.Add(store, batch, name);
                             }
                             work.history[name].Add(name, event);
                         }
                     }
                 });
    for (auto& [game, work] : works)
    {
        work.Merge(request, target.direction);
        CheckIdentities(db, game, work.plan.download);
        if (work.local.revision != Revision(db, game))
        {
            throw Error(7, "PLAN_CHANGED", "作品已变化，请重新预览");
        }
    }
    if (group && SelectedGames(db, request) != games)
    {
        throw Error(7, "PLAN_CHANGED", "分类成员已变化，请重新预览");
    }
    Json result;
    result["remote"] = request.remote;
    result["dry_run"] = request.preview;
    result["direction"] = target.direction;
    result["encrypt"] = target.settings.at("options").at("encrypt");
    if (group)
    {
        result["collection"] = request.collection;
        result["items"] = Json::array();
        result["failed"] = 0;
    }
    if (request.preview)
    {
        result["sync_state"] = token;
    }
    bool initialized = !store.fresh;
    for (auto& [game, work] : works)
    {
        auto& item = group ? result.at("items").emplace_back() : result;
        item["game_id"] = game;
        item["upload"] = NamesOf(work.plan.upload);
        if (group)
        {
            item["title"] = games.at(game);
            item["conflicts"] = NamesOf(work.plan.conflicts);
            item["download"] = NamesOf(work.plan.download);
        }
        else
        {
            item["conflicts"] = work.plan.conflicts;
            item["download"] = work.plan.download;
        }
        if (request.preview)
        {
            Json batch;
            work.cover.Prepare(store, work.plan, true, batch);
            work.screenshots.Upload(store, work.plan, batch);
            continue;
        }
        selected.game = game;
        try
        {
            ApplyWork(db, target, store, selected, work, initialized);
            item["revision"] = Revision(db, game);
            if (group)
            {
                item["ok"] = true;
            }
        }
        catch (const Error& error)
        {
            if (!group)
            {
                throw;
            }
            item["ok"] = false;
            item["error"]["code"] = error.code;
            item["error"]["exit_code"] = error.exit_code;
            item["error"]["retryable"] = error.retryable;
            result["failed"] = result.at("failed").get<int>() + 1;
        }
    }
    if (!request.preview && initialized && !works.empty())
    {
        Transaction tx(db);
        Baseline(db, target.remote, store.markers, true);
        tx.Commit();
    }
    result["transfer"] = store.Counts();
    return result;
}

template <typename Action> Result<Json> LibraryAccess(const fs::path& file, Access mode, Action action)
{
    return storage::Invoke(file, mode,
                           [&](Database& db)
                           {
                               try
                               {
                                   return action(db);
                               }
                               catch (const Json::exception&)
                               {
                                   throw Error(11, "INVALID_REPOSITORY", "个人资料批次或记录格式无效");
                               }
                           });
}
} // namespace

Result<Sync::Json> Sync::LibraryItems(const std::string& name) const
{
    return LibraryAccess(file_, Access::Read,
                         [&](Database& db)
                         {
                             return LibraryListing(db, name);
                         });
}

Result<Sync::Json> Sync::Exchange(const LibrarySync& request) const
{
    const bool group = !request.collection.empty();
    if ((!request.personal && !request.metadata && !request.cover && !request.screenshots) ||
        (group && (!request.game.empty() || !request.choices.empty() ||
                   !std::ranges::all_of(request.exclude, sync::Identifier))) ||
        (!group && (!sync::Identifier(request.game) || !request.exclude.empty())))
    {
        return Error(2, "INVALID_ARGUMENT", "请选择单个作品或本机分类和资料范围，冲突请按作品解决");
    }
    if (request.preview == request.confirmed || (request.confirmed && request.expectedState.empty()))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先预览，再附上本次 sync_state 确认资料同步");
    }
    return LibraryAccess(file_, request.preview ? Access::Read : Access::Write,
                         [&](Database& db)
                         {
                             const LibraryTarget target(db, request.remote);
                             return TrackTransfer(db, target.settings, !request.preview,
                                                  [&](TransferActivity& activity)
                                                  {
                                                      return ExchangeLibrary(db, request, target, activity);
                                                  });
                         });
}
} // namespace atri
