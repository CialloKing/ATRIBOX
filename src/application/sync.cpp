#include "application/sync_internal.hpp"

#include "sync/identity.hpp"
#include "sync/snapshots.hpp"
#include "sync/transfer.hpp"

#include <algorithm>
#include <optional>

namespace atri
{
namespace fs = std::filesystem;
namespace sync
{

std::uint64_t CacheBytes(const fs::path& root)
{
    CheckPath(root);
    std::uint64_t bytes = 0;
    if (fs::exists(root))
    {
        for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it)
        {
            if (Redirected(it->path()))
            {
                it.disable_recursion_pending();
            }
            else if (it->is_regular_file())
            {
                bytes += it->file_size();
            }
        }
    }
    return bytes;
}

Json VisibleArchive(Database& db, Json summary, const std::string& edition)
{
    if (!storage::ContainsPrivateData(db, summary.dump()))
    {
        return summary;
    }
    // 混合目标只返回本次版本，整库统计和历史淘汰列表无法安全归到单个作品。
    Json result;
    auto& rows = result["snapshots"] = Json::array();
    for (const auto& row : summary.at("snapshots"))
    {
        if (row.at("edition_id") == edition)
        {
            rows.push_back(row);
        }
    }
    return result;
}

std::string ReviewState(Database& db, const save::Scope& scope, const Json& target,
                        const SyncRequest& request, const Json& remote)
{
    if (!request.preview && request.expectedState.empty())
    {
        return "";
    }
    // 计数相同的两个远端也可能有不同内容。用实际引用或批次标识复核授权时的版本。
    Json state;
    state["remote"] = remote;
    state["target"] = target.at("id");
    state["policy"] = target.at("policy_state");
    if (target.contains("route"))
    {
        state["route"] = target.at("route");
    }
    if (target.contains("sources"))
    {
        state["sources"] = target.at("sources");
    }
    state["installation"] = request.installation;
    state["progress"] = request.progress;
    // 进度预览一次列出可选路线。确认时必须从同一组已复核的末端快照中选择。
    state["snapshot"] = request.progress ? "" : request.tag;
    state["push_game"] = request.pushGame;
    state["revision"] = scope.gameRevision;
    state["bindings"] = target.at("bindings");
    state["requested_game"] = request.remoteGame;
    state["requested_edition"] = request.remoteEdition;
    auto rows = db.Prepare(
        "SELECT id,revision,source_remote FROM sessions WHERE edition_id IN (SELECT id FROM editions "
        "WHERE game_id=?2) UNION ALL "
        "SELECT id,revision,source_remote FROM snapshots WHERE edition_id=?1 ORDER BY 1");
    rows.Bind(1, scope.edition);
    rows.Bind(2, scope.game);
    while (rows.Step())
    {
        state["records"][rows.Text(0)] = rows.Number(1);
        if (!rows.Text(2).empty())
        {
            state["origin"][rows.Text(0)] = rows.Text(2);
        }
    }
    auto removed = db.Prepare(
        "SELECT id,revision,deleted_by,source_remote FROM snapshot_removals WHERE edition_id=? ORDER BY id");
    removed.Bind(1, scope.edition);
    while (removed.Step())
    {
        auto& marker = state["removed"][removed.Text(0)];
        marker["revision"] = removed.Number(1);
        marker["deleted_by"] = removed.Text(2);
        marker["source"] = removed.Text(3);
    }
    const auto digest = Digest(state.dump());
    if (!request.expectedState.empty() && request.expectedState != digest)
    {
        throw Error(7, "PLAN_CHANGED", "同步范围、策略或记录已变化，请重新预览");
    }
    return digest;
}

Mapping Bind(const save::Scope& scope, const Json& target, const SyncRequest& request)
{
    const auto& bindings = target.at("bindings");
    const auto edition = bindings.value(scope.edition, scope.edition);
    Mapping mapping(scope.game, scope.edition, scope.game,
                    request.remoteEdition.empty() ? edition : request.remoteEdition);
    if (!Identifier(mapping.remoteEdition) || (!request.tag.empty() && !Identifier(request.tag)))
    {
        throw Error(2, "INVALID_IDENTIFIER", "请使用远端版本和快照的完整 UUID");
    }
    if (bindings.contains(scope.edition) && mapping.remoteEdition != edition)
    {
        throw Error(7, "BINDING_CONFLICT", "该版本已关联其他远端版本");
    }
    for (const auto& [local, remote] : bindings.items())
    {
        if (local != scope.edition && remote == mapping.remoteEdition)
        {
            throw Error(7, "BINDING_CONFLICT", "该远端版本已关联其他本机版本");
        }
    }
    return mapping;
}

void PinRepository(Database& db, const std::string& id, const std::string& repository)
{
    auto pin = db.Prepare("UPDATE remotes SET repository_id=? WHERE id=? AND repository_id=''");
    pin.Bind(1, repository);
    pin.Bind(2, id);
    pin.Step();
}

void Pin(Database& db, const Json& target, const Mapping& mapping, const Main& main)
{
    const auto id = target.at("id").get<std::string>();
    PinRepository(db, id, main.repository);
    auto link = db.Prepare("INSERT INTO sync_bindings(remote_id,edition_id,remote_game,remote_edition) "
                           "VALUES(?,?,?,?) ON CONFLICT(remote_id,edition_id) DO NOTHING");
    link.Bind(1, id);
    link.Bind(2, mapping.edition);
    link.Bind(3, mapping.remoteGame);
    link.Bind(4, mapping.remoteEdition);
    link.Step();
}

} // namespace sync
namespace
{
using namespace sync;
Main ReadGitMain(const Repository& git, const Index& refs, const Cipher& cipher, TransferActivity& activity)
{
    auto main = ReadMain(git, refs, cipher);
    for (const auto& [id, identity] : main.identities)
    {
        activity.games.insert(id);
    }
    return main;
}

Json Transfer(Database& db, const fs::path& file, const Repository& git, const Cipher& cipher,
              const Json& target, const SyncRequest& request, TransferActivity& activity)
{
    auto scope = save::Load(db, file, request.installation, request.progress);
    save::Guard(db, scope.edition);
    auto mapping = Bind(scope, target, request);
    const auto tag = request.tag.empty() || request.progress ? "" : Tag(mapping.remoteEdition, request.tag);
    const auto refs = git.Fetch(tag);
    const auto state = request.progress ? "" : ReviewState(db, scope, target, request, refs);
    auto main = ReadGitMain(git, refs, cipher, activity);
    const auto pinned = target.at("repository_id").get<std::string>();
    if (!pinned.empty() && (main.repository != pinned || (tag.empty() && !refs.contains(savesRef))))
    {
        throw Error(7, "REPOSITORY_CHANGED", "目标身份变化或数据分支丢失，已停止同步");
    }
    if (main.repository.empty())
    {
        main.repository = NewId();
    }
    GitSaves saves(git, cipher, main.repository, Index());
    Json result;
    Match(db, target, mapping, main, scope, request, tag.empty() && !request.progress, result);
    Editions editions;
    Archive archive;
    Index changes;
    const save::Objects objects(file);
    if (request.progress)
    {
        archive = ReadArchive(saves, refs, main);
        MergeRemovals(db, mapping, archive, nullptr, request.tag);
        return Progress(db, scope, target, request, mapping, archive, refs,
                        [&]
                        {
                            Download(saves, objects, mapping, archive, request.tag);
                        });
    }
    result["remote"] = request.remote;
    result["edition_id"] = mapping.edition;
    result["remote_edition"] = mapping.remoteEdition;
    result["dry_run"] = request.preview;
    if (!tag.empty())
    {
        if (main.deleted.contains(request.tag))
        {
            throw Error(3, "SNAPSHOT_NOT_FOUND", "该快照已移除");
        }
        MergeRemovals(db, mapping, archive, nullptr, request.tag);
        // 单次下载直接从标签根读取，不依赖汇总分支，也不发布本机记录。
        const auto tree = git.Root(refs.at(tag));
        auto row = ReadTree(saves, request.tag, tree, nullptr, &archive.sizes[request.tag]);
        Require(row.at("id") == request.tag && row.at("edition_id") == mapping.remoteEdition &&
                row.at("game_id") == mapping.remoteGame);
        archive.snapshots.emplace(request.tag, std::move(row));
        archive.trees[request.tag] = tree;
        auto& entry = archive.retained[request.tag];
        entry["edition_id"] = mapping.remoteEdition;
        entry["locked"] = true;
        entry["conflict"] = false;
    }
    else
    {
        archive = ReadArchive(saves, refs, main);
        Records local;
        {
            Transaction read(db, Access::Read);
            editions = SessionEditions(db, target, mapping, main);
            for (const auto& item : editions)
            {
                MergeSessions(main.sessions, LocalSessions(db, item, &target));
            }
            MergeRemovals(db, mapping, archive, &target, "");
            main.deleted = archive.deleted;
            local = LocalSnapshots(db, mapping, target);
            read.Commit();
        }
        MergeSnapshots(
            [&](const std::string& id, const Json& item)
            {
                AddTree(archive, saves, id, StoreTree(saves, objects, item));
            },
            mapping, local, archive, target.at("keep"));
        WriteMain(git, refs, main, cipher, changes);
        WriteArchive(saves, refs, main, archive, Names{mapping.remoteEdition}, changes);
    }
    result["changes"] = Json::array();
    for (const auto& [ref, id] : changes)
    {
        Json entry;
        entry["ref"] = ref;
        entry["action"] = id.empty() ? "remove" : refs.contains(ref) ? "update" : "create";
        result["changes"].push_back(entry);
    }
    result["archive"] = VisibleArchive(db, Statistics(archive), mapping.remoteEdition);
    SessionSummary(main, mapping, result, tag.empty());
    if (request.preview)
    {
        result["sync_state"] = state;
        return result;
    }
    Download(saves, objects, mapping, archive, request.tag);
    storage::Find(db, scope.game, scope.gameRevision);
    result["publication"] = tag.empty() ? git.Publish(refs, changes) : "download";
    // 网络操作期间不占用写事务。提交时再次合并本机新修订，不能覆盖刚刚修正的会话。
    Transaction tx(db);
    storage::Find(db, scope.game, scope.gameRevision);
    save::Guard(db, scope.edition);
    if (tag.empty())
    {
        ImportSessions(db, target, editions, main);
    }
    else
    {
        Pin(db, target, mapping, main);
    }
    SaveSnapshots(db, mapping, archive, request.tag, target.at("id"));
    RecordSnapshotSync(db, target.at("id"), mapping.remoteEdition, archive, request.tag);
    tx.Commit();
    return result;
}

Json ChangeMerge(Database& db, const Repository& git, const Index& refs, Main& main,
                 const SyncRequest& request)
{
    Json event;
    auto now = db.Prepare("SELECT strftime('%Y-%m-%dT%H:%M:%fZ','now')");
    Require(now.Step());
    const auto id = NewId();
    event["created_at"] = now.Text(0);
    event["schema_version"] = 1;
    event["merge_id"] = id;
    if (!request.undoMerge.empty())
    {
        const auto& undo = request.undoMerge;
        if (!main.merges.contains(undo) || main.merges.at(undo).contains("undo_of") ||
            std::ranges::any_of(main.merges,
                                [&](const auto& entry)
                                {
                                    return entry.second.value("undo_of", "") == undo;
                                }))
        {
            throw Error(7, "MERGE_CONFLICT", "找不到有效的合并记录或该记录已撤销");
        }
        event["undo_of"] = undo;
    }
    else
    {
        const auto& source = request.mergeSource;
        const auto& target = request.remoteGame;
        if (!main.identities.contains(source) || !main.identities.contains(target))
        {
            throw Error(3, "REMOTE_GAME_NOT_FOUND", "找不到要合并的远端作品");
        }
        if (main.canonical.at(source) != source || main.canonical.at(target) != target || source == target)
        {
            throw Error(7, "MERGE_CONFLICT", "请指定两个不同且未合并到其他作品的身份");
        }
        event["source_game_id"] = source;
        event["target_game_id"] = target;
        event["reason"] = "confirmed_same_work";
    }
    main.merges.emplace(id, event);
    ResolveMerges(main);
    Json result;
    DescribeIdentities(main, result);
    if (storage::ContainsPrivateData(db, result.dump()))
    {
        throw Error(5, "PERMISSION_DENIED", "目标包含隐藏作品");
    }
    result.erase("identities");
    result.erase("releases");
    result.erase("editions");
    result.erase("merges");
    result["event"] = event;
    result["dry_run"] = request.preview;
    if (!request.preview)
    {
        // 仅追加一个事件，不重新序列化其他文件。引用改变时必须重新核对合并对象。
        Index changes, files;
        files["merges/" + id + ".json"] = git.Blob(event.dump());
        changes[mainRef] = git.Commit(git.UpdateTree(main.root, files), refs.at(mainRef));
        result["publication"] = git.Publish(refs, changes);
    }
    return result;
}

Json CleanHistory(Database& db, const GitSaves& saves, const Json& target, const SyncRequest& request,
                  const Index& refs, const Main& main, Archive& archive, const Json& stats)
{
    const auto& git = saves.git;
    const auto& edition = request.remoteEdition;
    if (!main.editions.contains(edition) || !refs.contains(savesRef))
    {
        throw Error(3, "REMOTE_EDITION_NOT_FOUND", "目标中没有指定版本或快照汇总");
    }
    for (const auto& item : archive.anomalies)
    {
        if (item.at("reason") == "mismatch" || item.at("reason") == "missing")
        {
            throw Error(7, "TAG_CONFLICT", "先核对汇总与缺失或不一致的标签，再预览清理");
        }
    }
    // 本机刚加锁的快照也受保护，清理操作不顺带发布本机记录或改变远端锁定状态。
    std::set<std::string> locked;
    auto rows = db.Prepare("SELECT id FROM snapshots WHERE locked=1 AND id NOT IN private_ids");
    while (rows.Step())
    {
        if (archive.snapshots.contains(rows.Text(0)) &&
            archive.snapshots.at(rows.Text(0)).at("edition_id") == edition)
        {
            locked.insert(rows.Text(0));
        }
    }
    const auto keep = request.keep ? request.keep : target.at("keep").get<int>();
    Json state;
    state["remote_id"] = target.at("id");
    state["remote_edition"] = edition;
    state["keep"] = keep;
    state["refs"] = refs;
    state["locked"] = locked;
    const auto digest = Digest(state.dump());
    if (!request.preview && request.expectedState != digest)
    {
        throw Error(7, "PLAN_CHANGED", "目标引用、保留策略或本机锁定已变化，请重新预览清理");
    }
    Trim(archive, edition, keep, locked);
    Index changes;
    WriteArchive(saves, refs, main, archive, Names{edition}, changes);
    auto after = refs;
    Json result;
    result["remote"] = request.remote;
    result["remote_id"] = target.at("id");
    result["remote_edition"] = edition;
    result["keep"] = keep;
    result["dry_run"] = request.preview;
    result["sync_state"] = digest;
    result["remove"] = Json::array();
    for (const auto& [ref, oid] : changes)
    {
        if (ref == savesRef)
        {
            after[ref] = oid;
            continue;
        }
        std::string scope, id;
        Require(oid.empty() && ParseTag(ref, scope, id) && scope == edition && archive.expired.contains(id));
        after.erase(ref);
        result["remove"].push_back(id);
    }
    result["anomalies"] = stats.at("anomalies");
    result["cache_bytes"] = stats.at("cache_bytes");
    result["before"] = stats.at("scopes").at(edition);
    result["reachable_bytes_before"] = stats.at("reachable_bytes");
    result["reachable_bytes_after"] = git.Reachable(after);
    result["remote_physical_bytes"] = nullptr;
    result["remote_reclaimed_bytes"] = nullptr;
    // 预览的过期标签从计划后的范围统计中移除，孤立标签仍然可达。
    auto& anomalies = archive.anomalies;
    anomalies.erase(std::remove_if(anomalies.begin(), anomalies.end(),
                                   [&](const Json& item)
                                   {
                                       return changes.contains(item.at("ref"));
                                   }),
                    anomalies.end());
    result["after"] = GitScopes(git, after, main, archive).at(edition);
    if (!request.preview)
    {
        result["publication"] = git.Publish(refs, changes);
        RecordSnapshotSync(db, target.at("id"), edition, archive);
    }
    return result;
}

Json ForwardSources(Database& db, const save::Scope& scope, const Json& target)
{
    // 只读取本机已有绑定的来源策略，不联系其他目标，也不向目的地传递这些本机标识。
    auto rows = db.Prepare(R"sql(
        SELECT b.edition_id,r.id,r.kind,r.options
          FROM sync_bindings b JOIN remotes r ON b.remote_id=r.id
          JOIN editions e ON b.edition_id=e.id JOIN games g ON e.game_id=g.id
         WHERE g.id=?1 AND r.id<>?2 AND (r.kind='git' OR json_extract(r.options,'$.direction') IN ('both','download'))
           AND (g.hidden=0 OR EXISTS(SELECT 1 FROM private_sync WHERE game_id=g.id AND remote_id=r.id))
           AND ((?3 AND (r.kind='git' OR json_extract(r.options,'$.scope') IN ('both','sessions'))
                 AND EXISTS(SELECT 1 FROM sessions WHERE edition_id=b.edition_id AND source_remote=r.id))
             OR (?4 AND (r.kind='git' OR json_extract(r.options,'$.scope') IN ('both','saves'))
                 AND b.edition_id=?5 AND (
                    EXISTS(SELECT 1 FROM snapshots WHERE edition_id=b.edition_id AND source_remote=r.id)
                 OR EXISTS(SELECT 1 FROM snapshot_removals WHERE edition_id=b.edition_id AND source_remote=r.id))))
    )sql");
    const auto types = target.at("options").value("scope", "both");
    rows.Bind(1, scope.game);
    rows.Bind(2, target.at("id").get<std::string>());
    rows.Bind(3, types != "saves");
    rows.Bind(4, types != "sessions");
    rows.Bind(5, scope.edition);
    auto result = Json::object();
    while (rows.Step())
    {
        if (rows.Text(2) == "git")
        {
            result[rows.Text(0)][rows.Text(1)] = "both";
            continue;
        }
        const auto policy = RoutePolicy(db, rows.Text(1), scope.game, Json::parse(rows.Text(3)));
        if (policy.at("direction") == "download" || policy.at("direction") == "both")
        {
            result[rows.Text(0)][rows.Text(1)] = policy.at("scope");
        }
    }
    return result;
}

Json GitTarget(Database& db, const fs::path& file, const Json& target, const SyncRequest& request,
               bool inspect, bool merge, Diagnosis diagnosis, TransferActivity& activity)
{
    const auto id = target.at("id").get<std::string>();
    if (request.pushGame || !request.gameBatch.empty())
    {
        throw Error(2, "UNSUPPORTED_OPERATION", "该目标不支持此操作");
    }
    const auto cache = Below(fs::canonical(file).parent_path(), "git/" + id);
    const Cipher cipher(target.at("options"));
    Repository git(cache, target.at("url"));
    if (inspect || merge || request.importWork || request.clean)
    {
        const auto refs = git.Fetch("", merge || request.importWork || diagnosis == Diagnosis::Identity);
        auto main = ReadGitMain(git, refs, cipher, activity);
        GitSaves saves(git, cipher, main.repository, Index());
        if (target.at("repository_id") != "" && target.at("repository_id") != main.repository)
        {
            throw Error(7, "REPOSITORY_CHANGED", "目标仓库身份不符");
        }
        if (diagnosis == Diagnosis::Identity)
        {
            Json result;
            result["repository_id"] = main.repository;
            return result;
        }
        if (merge)
        {
            return ChangeMerge(db, git, refs, main, request);
        }
        if (request.importWork)
        {
            return ImportWork(db, target, main, request);
        }
        auto archive = ReadArchive(saves, refs, main, diagnosis);
        auto result = Statistics(archive);
        result["repository_id"] = main.repository;
        DescribeIdentities(main, result);
        if (storage::ContainsPrivateData(db, result.dump()))
        {
            throw Error(5, "PERMISSION_DENIED", "目标包含隐藏作品");
        }
        if (diagnosis != Diagnosis::None)
        {
            if (main.header.value("saves_initialized", false) && !refs.contains(savesRef))
            {
                auto& item = result["anomalies"].emplace_back();
                item["reason"] = "SAVES_INDEX_MISSING";
            }
            return result;
        }
        result["reachable_bytes"] = git.Reachable(refs);
        result["scopes"] = GitScopes(git, refs, main, archive, &result["game_storage"]);
        result["cache_bytes"] = CacheBytes(cache);
        result["remote_physical_bytes"] = nullptr;
        if (request.clean)
        {
            return CleanHistory(db, saves, target, request, refs, main, archive, result);
        }
        return result;
    }
    for (int attempt = 1;; ++attempt)
    {
        try
        {
            activity.retries = attempt - 1;
            auto result = Transfer(db, file, git, cipher, target, request, activity);
            result["attempts"] = attempt;
            return result;
        }
        catch (const Error& e)
        {
            if (e.code != "REMOTE_CHANGED" || attempt >= 4)
            {
                throw;
            }
        }
    }
}

Result<Json> AccessTarget(const fs::path& file, const SyncRequest& request, bool inspect,
                          Diagnosis diagnosis = Diagnosis::None)
{
    return storage::Invoke(
        file, inspect || request.preview ? Access::Read : Access::Write,
        [&](Database& db)
        {
            try
            {
                const bool merge = !request.mergeSource.empty() || !request.undoMerge.empty();
                auto target = Target(db, request.remote, true);
                const auto id = target.at("id").get<std::string>();
                Require(Identifier(id));
                if (!request.expectedTarget.empty() && request.expectedTarget != id)
                {
                    throw Error(7, "REMOTE_CHANGED", "目标已被替换，请重新授权");
                }
                if (!request.expectedPolicy.empty() && target.at("policy_state") != request.expectedPolicy)
                {
                    throw Error(7, "PLAN_CHANGED", "目标或同步策略已变化，请重新核对");
                }
                save::ScopeLock lock(file, "remote-" + id);
                if (Target(db, request.remote, true) != target)
                {
                    throw Error(7, "REMOTE_CHANGED", "目标配置已变化，请重试", true);
                }
                std::optional<save::Scope> outbound;
                std::string localGame;
                // 在任何远端访问前复核安装实例和授权。混合目标的全库检查会暴露历史快照。
                {
                    auto masked = db.Prepare(
                        "SELECT 1 FROM sync_bindings WHERE remote_id=? AND edition_id IN private_ids");
                    masked.Bind(1, id);
                    const bool mixed = masked.Step();
                    if (inspect || merge || request.clean || request.importWork || !request.gameBatch.empty())
                    {
                        if (mixed)
                        {
                            throw Error(5, "PERMISSION_DENIED", "目标包含隐藏作品，无法读取整库索引");
                        }
                        if (request.restoreGame)
                        {
                            const auto scope = save::Load(db, file, request.installation);
                            if (!target.at("bindings").contains(scope.edition) ||
                                storage::ContainsPrivateData(db, scope.game))
                            {
                                throw Error(7, "BINDING_REQUIRED", "请先确认该安装的版本关联");
                            }
                            localGame = scope.game;
                        }
                    }
                    else
                    {
                        const auto scope = save::Load(db, file, request.installation, false);
                        localGame = scope.game;
                        auto permission =
                            db.Prepare("SELECT hidden, EXISTS(SELECT 1 FROM private_sync "
                                       "WHERE game_id=?1 AND remote_id=?2) FROM games WHERE id=?1");
                        permission.Bind(1, scope.game);
                        permission.Bind(2, id);
                        if (!permission.Step() ||
                            (permission.Number(0) &&
                             (!permission.Number(1) || request.privateRevision != scope.gameRevision)) ||
                            (!permission.Number(0) && request.privateRevision) ||
                            storage::ContainsPrivateData(db, request.remoteEdition) ||
                            storage::ContainsPrivateData(db, request.remoteGame))
                        {
                            throw Error(5, "PERMISSION_DENIED", "隐私同步需要独立授权");
                        }
                        if (!request.pushGame && target.at("kind") != "git")
                        {
                            // 目标锁同时保护作品的授权。单份取回、启动前检查和后台重试都走此处。
                            const auto route = RoutePolicy(db, id, scope.game, target.at("options"));
                            if (!request.expectedRoute.empty() && request.expectedRoute != route.dump())
                            {
                                throw Error(7, "PLAN_CHANGED", "作品同步策略已变化，请重新预览");
                            }
                            if (route.at("direction") == "disabled")
                            {
                                throw Error(5, "ROUTE_DENIED", "此作品的同步范围与目标授权没有交集或已停用");
                            }
                            target["route"] = route;
                            target.at("options").update(route);
                        }
                        if (request.progress)
                        {
                            if (!scope.steam.empty())
                            {
                                throw Error(6, "STEAM_BACKUP_ONLY", "Steam 默认仅备份，不在启动前恢复存档");
                            }
                            if (!target.at("bindings").contains(scope.edition))
                            {
                                throw Error(7, "BINDING_REQUIRED", "请先在同步目标中确认版本关联");
                            }
                        }
                        else if (request.tag.empty() && !request.pushGame)
                        {
                            const auto direction = target.at("options").value("direction", "both");
                            if (direction == "both" || direction == "upload")
                            {
                                outbound = scope;
                            }
                        }
                    }
                }
                std::map<std::string, save::ScopeLock> sourceLocks;
                if (outbound)
                {
                    const auto& sources = target["sources"] = ForwardSources(db, *outbound, target);
                    if (!request.preview && !sources.empty())
                    {
                        // 锁定后重新读取，避免配置变更或解绑与发布交错。来源锁不等待其他目标。
                        for (const auto& edition : sources)
                        {
                            for (const auto& [source, type] : edition.items())
                            {
                                sourceLocks.try_emplace(source, file, "remote-" + source);
                            }
                        }
                        if (ForwardSources(db, *outbound, target) != sources)
                        {
                            throw Error(7, "PLAN_CHANGED", "转发来源或授权已变化，请重新预览");
                        }
                    }
                }
                return TrackTransfer(
                    db, target, !inspect && !request.preview,
                    [&](TransferActivity& activity)
                    {
                        if (!localGame.empty())
                        {
                            activity.games.insert(localGame);
                        }
                        if (Identifier(request.remoteGame))
                        {
                            activity.games.insert(request.remoteGame);
                        }
                        if (target.at("kind") == "git")
                        {
                            return GitTarget(db, file, target, request, inspect, merge, diagnosis, activity);
                        }
                        if (merge || request.clean)
                        {
                            throw Error(2, "UNSUPPORTED_OPERATION", "该操作仅支持 Git 目标");
                        }
                        return StandardTarget(db, file, target, request, inspect, diagnosis, activity);
                    });
            }
            catch (const Json::exception&)
            {
                throw Error(11, "INVALID_REPOSITORY", "同步清单或记录格式无效，已停止处理");
            }
        });
}
} // namespace

Result<sync::Json> sync::CheckTarget(const fs::path& file, const SyncRequest& request, Diagnosis diagnosis)
{
    return AccessTarget(file, request, true, diagnosis);
}

Result<Sync::Json> Sync::Inspect(const std::string& name) const
{
    SyncRequest request;
    request.remote = name;
    return AccessTarget(file_, request, true);
}

Result<Sync::Json> Sync::Run(const SyncRequest& request) const
{
    if (request.restoreGame)
    {
        if (request.installation.empty() || !ValidDigest(request.gameBatch) || !request.output.empty() ||
            request.pushGame || request.importWork || request.clean || !request.mergeSource.empty() ||
            !request.undoMerge.empty() || !request.tag.empty() || !request.remoteGame.empty() ||
            !request.remoteEdition.empty() || request.privateRevision)
        {
            return Error(2, "INVALID_ARGUMENT", "恢复本体需选择已关联的本机安装和远端批次");
        }
        if (request.preview == request.confirmed || (!request.preview && request.expectedState.empty()))
        {
            return Error(6, "CONFIRMATION_REQUIRED", "请先核对本体差异，确认时提供预览标识");
        }
    }
    else if (request.pruneGame)
    {
        return Error(2, "INVALID_ARGUMENT", "仅原地恢复本体时可选择移除多余文件");
    }
    if (request.progress)
    {
        if (request.remote.empty() || request.installation.empty() || !request.remoteEdition.empty() ||
            !request.remoteGame.empty() || request.importWork || request.clean || request.pushGame ||
            !request.gameBatch.empty() || !request.mergeSource.empty() || !request.undoMerge.empty() ||
            (request.preview && !request.tag.empty()))
        {
            return Error(2, "INVALID_ARGUMENT", "启动前检查仅使用已关联的安装实例和同步目标");
        }
        if (!request.preview && (request.expectedState.empty() || request.tag.empty()))
        {
            return Error(6, "CONFIRMATION_REQUIRED", "请先预览进度，再指定所选快照和预览标识");
        }
    }
    if (request.clean &&
        (!sync::Identifier(request.remoteEdition) || request.keep < 0 || request.keep > 10000 ||
         request.importWork || !request.mergeSource.empty() || !request.undoMerge.empty() ||
         !request.installation.empty() || !request.tag.empty()))
    {
        return Error(2, "INVALID_ARGUMENT", "清理需要独立的远端版本和有效的保留数量");
    }
    if (request.clean && !request.preview && request.expectedState.empty())
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请用 --dry-run 预览清理，再提供 --sync-state 和 --yes");
    }
    if (!request.preview && !request.confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先核对同步目标、版本和保留策略，再确认传输");
    }
    return AccessTarget(file_, request, false);
}
} // namespace atri
