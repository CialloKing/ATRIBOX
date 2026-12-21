#include "application/sync_internal.hpp"

#include "sync/snapshots.hpp"

#include <algorithm>

namespace atri
{
namespace sync
{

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
    state["revision"] = scope.gameRevision;
    state["bindings"] = target.at("bindings");
    auto rows = db.Prepare("SELECT id,revision FROM sessions WHERE edition_id=?1 UNION ALL "
                           "SELECT id,revision FROM snapshots WHERE edition_id=?1 ORDER BY 1");
    rows.Bind(1, scope.edition);
    while (rows.Step())
    {
        state["records"][rows.Text(0)] = rows.Number(1);
    }
    const auto digest = Digest(state.dump());
    if (!request.expectedState.empty() && request.expectedState != digest)
    {
        throw Error(7, "PLAN_CHANGED", "本地或远端记录已变化，请重新预览");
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

void Match(Database& db, const Json& target, Mapping& mapping, const Main& main, bool upload)
{
    if (main.editions.contains(mapping.remoteEdition))
    {
        mapping.remoteGame = main.editions.at(mapping.remoteEdition);
        auto link = db.Prepare("SELECT remote_game FROM sync_bindings WHERE remote_id=? AND edition_id=?");
        link.Bind(1, target.at("id").get<std::string>());
        link.Bind(2, mapping.edition);
        if (link.Step() && link.Text(0) != mapping.remoteGame)
        {
            throw Error(7, "BINDING_CONFLICT", "远端作品身份已变化");
        }
    }
    else if (!upload || mapping.remoteEdition != mapping.edition ||
             target.at("bindings").contains(mapping.edition))
    {
        throw Error(3, "REMOTE_EDITION_NOT_FOUND", "找不到指定的远端版本，请先检查目标");
    }
}

void Pin(Database& db, const Json& target, const Mapping& mapping, const Main& main)
{
    const auto id = target.at("id").get<std::string>();
    auto pin = db.Prepare("UPDATE remotes SET repository_id=? WHERE id=? AND repository_id=''");
    pin.Bind(1, main.repository);
    pin.Bind(2, id);
    pin.Step();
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
namespace fs = std::filesystem;
Json Transfer(Database& db, const fs::path& file, const Repository& git, const Json& target,
              const SyncRequest& request)
{
    auto scope = save::Load(db, file, request.installation, false);
    save::Guard(db, scope.edition);
    auto mapping = Bind(scope, target, request);
    const auto tag = request.tag.empty() ? "" : Tag(mapping.remoteEdition, request.tag);
    const auto refs = git.Fetch(tag);
    const auto state = ReviewState(db, scope, target, request, refs);
    auto main = ReadMain(git, refs);
    const auto pinned = target.at("repository_id").get<std::string>();
    if (!pinned.empty() && (main.repository != pinned || (tag.empty() && !refs.contains(savesRef))))
    {
        throw Error(7, "REPOSITORY_CHANGED", "目标身份变化或数据分支丢失，已停止同步");
    }
    if (main.repository.empty())
    {
        main.repository = NewId();
    }
    Match(db, target, mapping, main, true);
    Archive archive;
    Index changes;
    const save::Objects objects(file);
    Json result;
    result["remote"] = request.remote;
    result["edition_id"] = mapping.edition;
    result["remote_edition"] = mapping.remoteEdition;
    result["dry_run"] = request.preview;
    if (!tag.empty())
    {
        // 单次下载直接从标签根读取，不依赖汇总分支，也不发布本机记录。
        const auto tree = git.Root(refs.at(tag));
        auto row = ReadTree(git, tree, nullptr, &archive.sizes[request.tag]);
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
        archive = ReadArchive(git, refs, main);
        main.editions[mapping.remoteEdition] = mapping.remoteGame;
        Records local;
        {
            Transaction read(db, Access::Read);
            MergeSessions(main.sessions, LocalSessions(db, mapping));
            local = LocalSnapshots(db, mapping);
            read.Commit();
        }
        MergeSnapshots(
            [&](const std::string& id, const Json& item)
            {
                AddTree(archive, git, id, StoreTree(git, objects, item));
            },
            mapping, local, archive, target.at("keep"));
        WriteMain(git, refs, main, changes);
        WriteArchive(git, refs, main, archive, mapping, changes);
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
    result["sessions"] =
        std::count_if(main.sessions.begin(), main.sessions.end(),
                      [&](const auto& pair)
                      {
                          return tag.empty() && pair.second.at("edition_id") == mapping.remoteEdition;
                      });
    if (request.preview)
    {
        result["sync_state"] = state;
        return result;
    }
    Download(git, objects, mapping, archive, request.tag);
    storage::Find(db, scope.game, scope.gameRevision);
    result["publication"] = tag.empty() ? git.Publish(refs, changes) : "download";
    // 网络操作期间不占用写事务。提交时再次合并本机新修订，不能覆盖刚刚修正的会话。
    Transaction tx(db);
    storage::Find(db, scope.game, scope.gameRevision);
    save::Guard(db, scope.edition);
    Pin(db, target, mapping, main);
    if (tag.empty())
    {
        SaveSessions(db, mapping, main.sessions);
    }
    SaveSnapshots(db, mapping, archive, request.tag);
    tx.Commit();
    return result;
}

Result<Json> AccessTarget(const fs::path& file, const SyncRequest& request, bool inspect)
{
    return storage::Invoke(
        file, inspect || request.preview ? Access::Read : Access::Write,
        [&](Database& db)
        {
            try
            {
                const auto target = Target(db, request.remote, true);
                const auto id = target.at("id").get<std::string>();
                Require(Identifier(id));
                if (!request.expectedTarget.empty() && request.expectedTarget != id)
                {
                    throw Error(7, "REMOTE_CHANGED", "目标已被替换，请重新授权");
                }
                save::ScopeLock lock(file, "remote-" + id);
                if (Target(db, request.remote, true) != target)
                {
                    throw Error(7, "REMOTE_CHANGED", "目标配置已变化，请重试", true);
                }
                // 在任何远端访问前复核安装实例和授权。混合目标的全库检查会暴露历史快照。
                {
                    auto masked = db.Prepare(
                        "SELECT 1 FROM sync_bindings WHERE remote_id=? AND edition_id IN private_ids");
                    masked.Bind(1, id);
                    const bool mixed = masked.Step();
                    if (inspect || !request.gameBatch.empty())
                    {
                        if (mixed)
                        {
                            throw Error(5, "PERMISSION_DENIED", "目标包含隐藏作品，无法读取整库索引");
                        }
                    }
                    else
                    {
                        const auto scope = save::Load(db, file, request.installation, false);
                        auto permission =
                            db.Prepare("SELECT hidden, EXISTS(SELECT 1 FROM private_sync "
                                       "WHERE game_id=?1 AND remote_id=?2) FROM games WHERE id=?1");
                        permission.Bind(1, scope.game);
                        permission.Bind(2, id);
                        if (!permission.Step() ||
                            (permission.Number(0) &&
                             (!permission.Number(1) || request.privateRevision != scope.gameRevision)) ||
                            (!permission.Number(0) && request.privateRevision) ||
                            storage::ContainsPrivateData(db, request.remoteEdition))
                        {
                            throw Error(5, "PERMISSION_DENIED", "隐私同步需要独立授权");
                        }
                    }
                }
                if (target.at("kind") != "git")
                {
                    return StandardTarget(db, file, target, request, inspect);
                }
                if (request.pushGame || !request.gameBatch.empty())
                {
                    throw Error(2, "UNSUPPORTED_OPERATION", "该目标不支持此操作");
                }
                const auto cache = Below(fs::canonical(file).parent_path(), "git/" + id);
                Repository git(cache, target.at("url"));
                if (inspect)
                {
                    const auto refs = git.Fetch();
                    const auto main = ReadMain(git, refs);
                    if (target.at("repository_id") != "" && target.at("repository_id") != main.repository)
                    {
                        throw Error(7, "REPOSITORY_CHANGED", "目标仓库身份不符");
                    }
                    auto result = Statistics(ReadArchive(git, refs, main));
                    result["repository_id"] = main.repository;
                    result["editions"] = main.editions;
                    result["sessions"] = main.sessions.size();
                    result["reachable_bytes"] = git.Reachable(refs);
                    std::uint64_t bytes = 0;
                    for (const auto& entry : fs::recursive_directory_iterator(cache))
                    {
                        if (!Redirected(entry.path()) && entry.is_regular_file())
                        {
                            bytes += entry.file_size();
                        }
                    }
                    result["cache_bytes"] = bytes;
                    result["remote_physical_bytes"] = nullptr;
                    if (storage::ContainsPrivateData(db, result.dump()))
                    {
                        throw Error(5, "PERMISSION_DENIED", "目标包含隐藏作品");
                    }
                    return result;
                }
                for (int attempt = 1;; ++attempt)
                {
                    try
                    {
                        auto result = Transfer(db, file, git, target, request);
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
            catch (const Json::exception&)
            {
                throw Error(11, "INVALID_REPOSITORY", "同步清单或记录格式无效，已停止处理");
            }
        });
}
} // namespace

Result<Sync::Json> Sync::Inspect(const std::string& name) const
{
    SyncRequest request;
    request.remote = name;
    return AccessTarget(file_, request, true);
}

Result<Sync::Json> Sync::Run(const SyncRequest& request) const
{
    if (!request.preview && !request.confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先核对同步目标、版本和保留策略，再确认传输");
    }
    return AccessTarget(file_, request, false);
}
} // namespace atri
