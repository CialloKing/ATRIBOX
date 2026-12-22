#include "application/game_transfer.hpp"
#include "application/sync_internal.hpp"

#include <algorithm>

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
void Baseline(Database& db, const std::string& id, const Names& markers, bool save)
{
    if (!save)
    {
        auto rows = db.Prepare("SELECT batch FROM deliveries WHERE remote_id=?");
        rows.Bind(1, id);
        while (rows.Step())
        {
            if (!markers.contains(rows.Text(0)))
            {
                throw Error(7, "REMOTE_CHANGED", "已确认的批次丢失，请检查目标和目录权限", true);
            }
        }
        return;
    }
    for (const auto& marker : markers)
    {
        auto insert = db.Prepare("INSERT OR IGNORE INTO deliveries(remote_id,batch) VALUES(?,?)");
        insert.Bind(1, id);
        insert.Bind(2, marker);
        insert.Step();
    }
}

Json Standard(Database& db, const fs::path& file, const Json& target, const SyncRequest& request,
              bool inspect, Diagnosis diagnosis = Diagnosis::None)
{
    const auto& options = target.at("options");
    const auto& direction = options.at("direction");
    const bool single = !request.tag.empty();
    const bool upload = direction != "download" && !single && request.gameBatch.empty();
    const bool download = direction != "upload" && !request.pushGame;
    const bool sessions = options.at("scope") != "saves" && !single && !request.pushGame;
    const bool saves = options.at("scope") != "sessions" && !request.pushGame;
    if (direction == "disabled" || (single && (!download || !saves)) || (request.pushGame && !upload) ||
        (!request.gameBatch.empty() && !download))
    {
        throw Error(5, "ROUTE_DENIED", "传输方向或数据类型未获此目标授权");
    }
    const auto profile = fs::canonical(file).parent_path();
    TransferStore store(profile, target, inspect || request.preview);
    if (diagnosis == Diagnosis::Identity)
    {
        Json result;
        result["repository_id"] = store.fresh ? "" : store.repository;
        return result;
    }
    const auto id = target.at("id").get<std::string>();
    Baseline(db, id, store.markers, false);
    auto catalog = ReadCatalog(store, diagnosis);
    if (request.importWork)
    {
        if (!download || !sessions)
        {
            throw Error(5, "ROUTE_DENIED", "导入作品和会话需要允许下载会话");
        }
        return ImportWork(db, target, catalog.main, request);
    }
    if (inspect)
    {
        auto result = Summary(catalog);
        if (storage::ContainsPrivateData(db, result.dump()))
        {
            throw Error(5, "PERMISSION_DENIED", "目标包含隐藏作品");
        }
        result["kind"] = target.at("kind");
        result["batches"] = store.markers.size();
        result["empty"] = store.fresh;
        if (store.fresh)
        {
            result["repository_id"] = "";
        }
        result["transfer"] = store.Counts();
        return result;
    }
    if (!request.gameBatch.empty())
    {
        if (catalog.games.contains(request.gameBatch) &&
            storage::ContainsPrivateData(db, catalog.games.at(request.gameBatch).at("edition_id")))
        {
            throw Error(5, "PERMISSION_DENIED", "无法取回隐藏作品");
        }
        return ExportGame(store, catalog, profile, target, request);
    }

    const auto scope = save::Load(db, file, request.installation, request.pushGame);
    save::Guard(db, scope.edition);
    Json revision;
    if (request.preview || !request.expectedState.empty())
    {
        revision["repository"] = store.fresh ? "" : store.repository;
        revision["markers"] = store.markers;
    }
    auto mapping = Bind(scope, target, request);
    auto& main = catalog.main;
    auto& archive = catalog.archive;
    Json result;
    const bool changed = Match(db, target, mapping, main, scope, request, upload, result);
    GameSources sources;
    if (request.pushGame)
    {
        sources = SelectGameFiles(scope, profile, target, request, revision, result);
    }
    const auto state = ReviewState(db, scope, target, request, revision);
    auto& edition = mapping.remoteEdition;
    if (single)
    {
        if (!archive.snapshots.contains(request.tag) ||
            archive.snapshots.at(request.tag).at("edition_id") != edition)
        {
            throw Error(3, "SNAPSHOT_NOT_FOUND", "该版本没有指定快照");
        }
        archive.retained.at(request.tag)["locked"] = true;
    }

    result["remote"] = request.remote;
    result["edition_id"] = mapping.edition;
    const bool syncSaves = saves && main.editions.contains(edition);
    result["remote_edition"] = main.editions.contains(edition) ? edition : "";
    result["dry_run"] = request.preview;
    if (request.preview)
    {
        result["sync_state"] = state;
    }
    result["kind"] = target.at("kind");
    result["direction"] = direction;
    result["changes"] = Json::array();
    std::string origin;
    {
        auto device = db.Prepare("SELECT id FROM devices LIMIT 1");
        Require(device.Step());
        origin = device.Text(0);
    }
    const auto editions = sessions ? SessionEditions(db, target, mapping, main) : Editions();
    auto publish = [&](const Mapping& item, const std::string& domain, Json batch)
    {
        storage::Find(db, scope.game, scope.gameRevision);
        batch["edition_id"] = item.remoteEdition;
        batch["game_id"] = item.remoteGame;
        batch["device_id"] = origin;
        batch["identity"] = main.identities.at(item.remoteGame);
        batch["release"] = main.releases.at(item.remoteEdition);
        Json change;
        change["ref"] = domain;
        change["action"] = "publish";
        result["changes"].push_back(change);
        const auto marker = store.Publish(domain, std::move(batch));
        if (domain == "game" && !request.preview)
        {
            result["batch"] = marker.substr(marker.size() - 64);
        }
    };

    const save::Objects objects(file);
    if (download && syncSaves && !request.preview)
    {
        ImportFiles(store, catalog, mapping, objects, request.tag);
    }
    if (upload)
    {
        store.Initialize();
        if (request.pushGame)
        {
            Json batch;
            for (const auto& [name, path] : sources)
            {
                batch["files"][name] = store.Upload("game", path);
                if (request.preview)
                {
                    result["included"].push_back(name);
                }
            }
            for (const auto& [hash, old] : catalog.games)
            {
                if (old.at("edition_id") == edition && old.at("files") == batch.at("files"))
                {
                    result["batch"] = hash;
                    break;
                }
            }
            if (!result.contains("batch"))
            {
                publish(mapping, "game", std::move(batch));
            }
        }
        for (const auto& item : editions)
        {
            Records delta;
            const auto local = LocalSessions(db, item);
            for (const auto& [key, row] : local)
            {
                if (!main.sessions.contains(key) || main.sessions.at(key).at("revision") < row.at("revision"))
                {
                    delta.emplace(key, row);
                }
            }
            MergeSessions(main.sessions, local);
            if ((item.remoteEdition == edition && changed) || !delta.empty())
            {
                Json batch;
                batch["sessions"] = delta;
                publish(item, "sessions", std::move(batch));
            }
        }
        if (saves)
        {
            const auto local = LocalSnapshots(db, mapping);
            auto delta = MergeSaves(store, catalog, mapping, objects, local, target.at("keep"));
            if (!delta.at("snapshots").empty() || !delta.at("expired").empty() || (changed && !sessions))
            {
                publish(mapping, "saves", std::move(delta));
            }
        }
    }
    result["transfer"] = store.Counts();
    result["archive"] = VisibleArchive(db, Statistics(archive), mapping.remoteEdition);
    SessionSummary(main, mapping, result, sessions);
    if (!request.preview)
    {
        Transaction tx(db);
        storage::Find(db, scope.game, scope.gameRevision);
        save::Guard(db, scope.edition);
        if (download && sessions)
        {
            ImportSessions(db, target, editions, main);
        }
        else
        {
            Pin(db, target, mapping, main);
        }
        if (download && syncSaves)
        {
            SaveSnapshots(db, mapping, archive, request.tag);
        }
        if (syncSaves)
        {
            RecordSnapshotSync(db, id, edition, archive, request.tag);
        }
        Baseline(db, id, store.markers, true);
        tx.Commit();
    }
    return result;
}
} // namespace

Json StandardTarget(Database& db, const fs::path& file, const Json& target, const SyncRequest& request,
                    bool inspect, Diagnosis diagnosis)
{
    if (inspect || request.preview || request.importWork || request.pushGame || !request.gameBatch.empty() ||
        !request.tag.empty())
    {
        return Standard(db, file, target, request, inspect, diagnosis);
    }
    // 仅普通同步允许离线排队。本体和单次取回始终需要用户重新选择。
    const auto id = target.at("id").get<std::string>();
    const auto scope = save::Load(db, file, request.installation, false);
    const auto edition = Bind(scope, target, request).remoteEdition;
    try
    {
        auto result = Standard(db, file, target, request, false);
        auto done = db.Prepare("DELETE FROM transfers WHERE remote_id=? AND installation_id=?");
        done.Bind(1, id);
        done.Bind(2, request.installation);
        done.Step();
        return result;
    }
    catch (const Error& e)
    {
        // 显式指定的作品不能在重试时降级成一次无约束的自动匹配。
        if (e.retryable && request.remoteGame.empty())
        {
            auto queue = db.Prepare(R"sql(
                INSERT INTO transfers(remote_id,installation_id,remote_edition,attempts,retry_after,error)
                VALUES(?,?,?,1,unixepoch()+5,?)
                ON CONFLICT(remote_id,installation_id) DO UPDATE SET
                remote_edition=excluded.remote_edition,error=excluded.error,attempts=attempts+1,
                retry_after=unixepoch()+min(3600,5 << min(10,attempts))
            )sql");
            queue.Bind(1, id);
            queue.Bind(2, request.installation);
            queue.Bind(3, edition);
            queue.Bind(4, e.code);
            queue.Step();
        }
        throw;
    }
}
} // namespace atri::sync
