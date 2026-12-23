#include "application/automation_internal.hpp"
#include "application/game_transfer.hpp"
#include "application/sync_internal.hpp"

#include <algorithm>

namespace atri::sync
{
namespace fs = std::filesystem;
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

namespace
{
std::size_t IncomingSessions(Database& db, const Main& main, const Mapping& mapping)
{
    auto row = db.Prepare("SELECT revision,state='deleted' AND deleted_by IS NULL FROM sessions WHERE id=?");
    std::size_t incoming = 0;
    for (const auto& [id, session] : main.sessions)
    {
        if (main.editions.at(session.at("edition_id").get<std::string>()) == mapping.remoteGame)
        {
            row.Bind(1, id);
            if (!row.Step() || (!row.Number(1) && row.Number(0) < session.at("revision").get<std::int64_t>()))
            {
                ++incoming;
            }
            row.Reset();
        }
    }
    return incoming;
}

std::size_t IncomingSnapshots(Database& db, const Json& snapshots)
{
    // 保留策略可能在本轮淘汰部分记录。按筛选后的清单统计会进入本机时间线的新快照。
    auto count = db.Prepare("SELECT count(*) FROM json_each(?) j WHERE NOT EXISTS "
                            "(SELECT 1 FROM snapshots WHERE id=json_extract(j.value,'$.id')) AND NOT EXISTS "
                            "(SELECT 1 FROM snapshot_removals WHERE id=json_extract(j.value,'$.id'))");
    count.Bind(1, snapshots.dump());
    Require(count.Step());
    return static_cast<std::size_t>(count.Number(0));
}

Json Standard(Database& db, const fs::path& file, const Json& target, const SyncRequest& request,
              bool inspect, Diagnosis diagnosis, TransferActivity& activity)
{
    const auto& options = target.at("options");
    const auto& direction = options.at("direction");
    const bool single = !request.tag.empty() || request.progress;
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
    TransferStore store(profile, target, inspect || request.preview, &activity);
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
        auto result = Summary(catalog, diagnosis);
        if (storage::ContainsPrivateData(db, result.dump()))
        {
            throw Error(5, "PERMISSION_DENIED", "目标包含隐藏作品");
        }
        result["kind"] = target.at("kind");
        if (diagnosis == Diagnosis::None)
        {
            result["cache_bytes"] = CacheBytes(Below(profile, "transfers/" + id));
            result["remote_physical_bytes"] = nullptr;
        }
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
        if (request.restoreGame)
        {
            return RestoreGame(db, store, catalog, target, request);
        }
        return ExportGame(store, catalog, profile, target, request);
    }

    const auto scope = save::Load(db, file, request.installation, request.pushGame || request.progress);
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
    auto deleted =
        saves ? MergeRemovals(db, mapping, archive, upload ? &target : nullptr, request.tag) : Json::object();
    if (request.progress)
    {
        return Progress(db, scope, target, request, mapping, archive, revision,
                        [&]
                        {
                            ImportFiles(store, catalog, mapping, save::Objects(file), request.tag);
                        });
    }
    GameSources sources;
    if (request.pushGame)
    {
        sources = SelectGameFiles(scope, profile, &target, request, revision, result);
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
    result["direction"] = upload && download ? "both" : upload ? "upload" : "download";
    result["trigger"] = options.at("trigger");
    result["keep"] = target.at("keep");
    result["game_id"] = mapping.game;
    result["installation_id"] = request.installation;
    result["scope"] = request.pushGame        ? "game"
                      : sessions && syncSaves ? "both"
                      : sessions              ? "sessions"
                                              : "saves";
    result["changes"] = Json::array();
    std::string origin;
    {
        auto device = db.Prepare("SELECT id FROM current_device LIMIT 1");
        Require(device.Step());
        origin = device.Text(0);
    }
    const auto editions = sessions ? SessionEditions(db, target, mapping, main) : Editions();
    auto& range = result["range"] = Json::object();
    if (sessions)
    {
        auto& records = range["sessions"];
        for (const auto& item : editions)
        {
            records["editions"].push_back(item.remoteEdition);
        }
        records["download"] = download ? IncomingSessions(db, main, mapping) : 0;
        records["upload"] = 0;
    }
    if (syncSaves)
    {
        auto& snapshots = range["saves"];
        snapshots["edition_id"] = edition;
        snapshots["upload"] = 0;
        snapshots["expire"] = 0;
        if (!deleted.empty())
        {
            snapshots["delete"] = deleted.size();
        }
    }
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
            MergeSessions(main.sessions, LocalSessions(db, item, &target), &delta);
            auto& count = range.at("sessions").at("upload");
            count = count.get<std::size_t>() + delta.size();
            if ((item.remoteEdition == edition && changed) || !delta.empty())
            {
                Json batch;
                batch["sessions"] = delta;
                publish(item, "sessions", std::move(batch));
            }
        }
        if (saves)
        {
            const auto local = LocalSnapshots(db, mapping, target);
            auto delta = MergeSaves(store, catalog, mapping, objects, local, target.at("keep"));
            range.at("saves")["upload"] = delta.at("snapshots").size();
            range.at("saves")["expire"] = delta.at("expired").size();
            if (!deleted.empty() || !delta.at("snapshots").empty() || !delta.at("expired").empty() ||
                (changed && !sessions))
            {
                if (!deleted.empty())
                {
                    // 已有对象同时写入目标级屏蔽，旧读取器也能排除已移除的快照。
                    for (const auto& [key, marker] : deleted.items())
                    {
                        if (archive.expired.contains(key))
                        {
                            delta["expired"][key] = archive.expired.at(key);
                        }
                    }
                    delta["deleted"] = std::move(deleted);
                }
                publish(mapping, "saves", std::move(delta));
            }
        }
    }
    result["transfer"] = store.Counts();
    result["archive"] = syncSaves ? Statistics(archive, edition, request.tag) : Statistics(Archive());
    if (syncSaves)
    {
        range.at("saves")["download"] =
            download ? IncomingSnapshots(db, result.at("archive").at("snapshots")) : 0;
    }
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
            SaveSnapshots(db, mapping, archive, request.tag, id);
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
                    bool inspect, Diagnosis diagnosis, TransferActivity& activity)
{
    if (inspect || request.preview || request.progress || request.importWork || request.pushGame ||
        !request.gameBatch.empty() || !request.tag.empty())
    {
        return Standard(db, file, target, request, inspect, diagnosis, activity);
    }
    // 仅普通同步允许离线排队。本体和单次取回始终需要用户重新选择。
    const auto id = target.at("id").get<std::string>();
    const auto scope = save::Load(db, file, request.installation, false);
    const auto edition = Bind(scope, target, request).remoteEdition;
    const auto& trigger = target.at("options").at("trigger");
    const bool automatic = (trigger == "retry" || trigger == "changes") &&
                           target.at("bindings").contains(scope.edition) && !automation::Delegated() &&
                           !request.privateRevision && request.remoteGame.empty();
    std::string ticket;
    {
        // 其他入口可能已完成、撤权或重新退避。释放读取游标后才开始传输。
        auto pending =
            db.Prepare("SELECT ticket,attempts,automatic AND retry_after<=unixepoch(),remote_edition "
                       "FROM transfers WHERE remote_id=? AND installation_id=?");
        pending.Bind(1, id);
        pending.Bind(2, request.installation);
        const bool found = pending.Step();
        if (found)
        {
            ticket = pending.Text(0);
            activity.retries = pending.Number(1) > 0;
        }
        if (!request.automaticTicket.empty() && (!automatic || ticket != request.automaticTicket ||
                                                 !pending.Number(2) || pending.Text(3) != edition))
        {
            throw Error(7, "PLAN_CHANGED", "待重试传输已变化");
        }
    }
    const auto pause = [&](const std::string& code)
    {
        if (!ticket.empty() && !automation::Delegated() && !request.privateRevision)
        {
            // 认证、内容或基线冲突需要人工处理，不能让后台持续访问故障目标。
            auto update = db.Prepare("UPDATE transfers SET automatic=0,error=?,attempts=attempts+1 "
                                     "WHERE remote_id=? AND installation_id=?");
            update.Bind(1, code);
            update.Bind(2, id);
            update.Bind(3, request.installation);
            update.Step();
        }
    };
    try
    {
        auto result = Standard(db, file, target, request, false, diagnosis, activity);
        // 传输期间新建的快照或会话可能尚未发送，只能确认启动时读取的那一批。
        auto done = db.Prepare("DELETE FROM transfers WHERE remote_id=? AND installation_id=? AND ticket=?");
        done.Bind(1, id);
        done.Bind(2, request.installation);
        done.Bind(3, ticket);
        done.Step();
        return result;
    }
    catch (const Error& e)
    {
        // 助手审批和隐私授权只覆盖当次操作，不得转为所有者的待办。
        if (e.retryable && request.remoteGame.empty() && !automation::Delegated() && !request.privateRevision)
        {
            auto queue = db.Prepare(R"sql(
                INSERT INTO transfers(remote_id,installation_id,remote_edition,attempts,retry_after,error,automatic,ticket)
                VALUES(?,?,?,1,unixepoch()+5,?,?,?)
                ON CONFLICT(remote_id,installation_id) DO UPDATE SET
                remote_edition=excluded.remote_edition,error=excluded.error,attempts=attempts+1,
                retry_after=unixepoch()+min(3600,5 << min(10,attempts)),automatic=excluded.automatic,
                ticket=excluded.ticket
            )sql");
            queue.Bind(1, id);
            queue.Bind(2, request.installation);
            queue.Bind(3, edition);
            queue.Bind(4, e.code);
            queue.Bind(5, automatic);
            queue.Bind(6, NewId());
            queue.Step();
        }
        else if (!e.retryable)
        {
            pause(e.code);
        }
        throw;
    }
    catch (const Json::exception&)
    {
        pause("INVALID_REPOSITORY");
        throw;
    }
    catch (const fs::filesystem_error&)
    {
        pause("FILE_ACCESS_FAILED");
        throw;
    }
}
} // namespace atri::sync
