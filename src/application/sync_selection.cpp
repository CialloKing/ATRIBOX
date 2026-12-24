#include "application/sync_selection.hpp"
#include "application/automation_internal.hpp"
#include <algorithm>

namespace atri
{
namespace sync
{
namespace
{
bool Includes(const std::string& scope, const std::string& module)
{
    return scope.empty() || scope == "both" || scope == module;
}

Json Sources(Database& db, const std::string& remote, const SelectionList& items)
{
    // 来源只依赖本机绑定和当前授权。按版本筛选，不能把另一目标禁用的数据转发出去。
    auto result = Json::object();
    auto rows = db.Prepare(R"sql(
        SELECT b.edition_id,r.id,r.options,e.game_id FROM sync_bindings b
        JOIN remotes r ON b.remote_id=r.id JOIN editions e ON e.id=b.edition_id
        JOIN games g ON g.id=e.game_id
        WHERE r.id<>? AND (g.hidden=0 OR EXISTS(
            SELECT 1 FROM private_sync WHERE game_id=g.id AND remote_id=r.id))
    )sql");
    rows.Bind(1, remote);
    std::map<std::string, const Selection*> selected;
    for (const auto& item : items)
    {
        if (item.upload)
        {
            selected.emplace(item.scope.edition, &item);
        }
    }
    while (rows.Step())
    {
        const auto it = selected.find(rows.Text(0));
        if (it == selected.end())
        {
            continue;
        }
        const auto policy = RoutePolicy(db, rows.Text(1), rows.Text(3), Json::parse(rows.Text(2)));
        if (policy.at("direction") != "download" && policy.at("direction") != "both")
        {
            continue;
        }
        const auto has = [&](const char* sql)
        {
            auto row = db.Prepare(sql);
            row.Bind(1, rows.Text(0));
            row.Bind(2, rows.Text(1));
            return row.Step();
        };
        if ((it->second->sessions && policy.at("scope") != "saves" &&
             has("SELECT 1 FROM sessions WHERE edition_id=?1 AND source_remote=?2")) ||
            (it->second->saves && policy.at("scope") != "sessions" &&
             has("SELECT 1 FROM snapshots WHERE edition_id=?1 AND source_remote=?2 UNION ALL "
                 "SELECT 1 FROM snapshot_removals WHERE edition_id=?1 AND source_remote=?2")))
        {
            result[rows.Text(0)][rows.Text(1)] = policy.at("scope");
        }
    }
    return result;
}
} // namespace

std::string Selection::Modules() const
{
    return sessions && saves ? "both" : sessions ? "sessions" : "saves";
}

SelectionList Select(Database& db, Json& target, const SyncRequest& request,
                     std::map<std::string, save::ScopeLock>& locks)
{
    const bool precise = !request.installation.empty() || !request.edition.empty();
    const bool group = !request.selection.empty() || !request.collection.empty() ||
                       request.games.size() > 1 || !request.tickets.empty();
    const int selectors = !request.installation.empty() + !request.edition.empty() +
                          !request.selection.empty() + !request.games.empty() + !request.collection.empty() +
                          !request.tickets.empty();
    if (selectors != 1 ||
        (!request.modules.empty() && request.modules != "both" && request.modules != "sessions" &&
         request.modules != "saves") ||
        (!request.selection.empty() && request.selection != "all" && request.selection != "unlinked" &&
         request.selection != "changed") ||
        (!request.remoteEdition.empty() && !precise) || (group && !request.remoteGame.empty()) ||
        !std::ranges::all_of(request.games, Identifier))
    {
        throw Error(2, "INVALID_ARGUMENT",
                    "请指定一种同步范围及有效的模块。关联远端身份时请选择单个作品或版本");
    }
    if ((request.privateRevision && request.installation.empty()) ||
        (automation::Delegated() && request.installation.empty()) ||
        storage::ContainsPrivateData(db, request.remoteGame) ||
        storage::ContainsPrivateData(db, request.remoteEdition))
    {
        throw Error(5, "PERMISSION_DENIED", "请核对作品和同步授权");
    }
    const auto remote = target.at("id").get<std::string>();
    const auto& options = target.at("options");
    if (options.at("direction") == "disabled" || (!request.modules.empty() && request.modules != "both" &&
                                                  !Includes(options.at("scope"), request.modules)))
    {
        throw Error(5, "ROUTE_DENIED", "目标策略不允许此次同步");
    }
    if (!request.event.empty())
    {
        auto pending = db.Prepare("SELECT 1 FROM sync_events WHERE remote_id=? AND event=? AND ticket=? AND "
                                  "retry_after BETWEEN 1 AND unixepoch()");
        pending.Bind(1, remote);
        pending.Bind(2, request.event);
        pending.Bind(3, request.eventTicket);
        if (!pending.Step() || options.at("trigger") != "changes" ||
            options.at(request.event) != request.modules)
        {
            throw Error(7, "PLAN_CHANGED", "自动同步事件已变化");
        }
    }
    Names wanted(request.games.begin(), request.games.end());
    if (!request.collection.empty())
    {
        for (const auto& [game, title] : CollectionGames(db, request.collection, {}))
        {
            wanted.insert(game);
        }
    }
    auto rows = db.Prepare(R"sql(
        SELECT g.id,e.id,g.revision,g.hidden,
          (SELECT min(s.app_id) FROM steam_apps s JOIN installations i ON i.id=s.installation_id WHERE i.edition_id=e.id),
          (SELECT executable FROM local_installations WHERE id=?1 AND edition_id=e.id),
          EXISTS(SELECT 1 FROM private_sync WHERE game_id=g.id AND remote_id=?2)
          FROM editions e JOIN accessible_games g ON g.id=e.game_id
         WHERE g.deleted_at IS NULL AND (?1='' OR EXISTS(SELECT 1 FROM local_installations WHERE id=?1 AND edition_id=e.id))
           AND (?3='' OR e.id=?3) ORDER BY g.id,e.id
    )sql");
    rows.Bind(1, request.installation);
    rows.Bind(2, remote);
    rows.Bind(3, request.edition);
    SelectionList items;
    Names seen;
    while (rows.Step())
    {
        const auto game = rows.Text(0), edition = rows.Text(1);
        if ((!request.games.empty() || !request.collection.empty()) && !wanted.contains(game))
        {
            continue;
        }
        if ((rows.Number(3) && (!rows.Number(6) || request.privateRevision != rows.Number(2))) ||
            (!rows.Number(3) && request.privateRevision))
        {
            if (precise)
            {
                throw Error(5, "PERMISSION_DENIED", "隐私同步需要独立授权");
            }
            continue;
        }
        seen.insert(game);
        const auto route = RoutePolicy(db, remote, game, options);
        Selection item;
        item.upload = route.at("direction") == "both" || route.at("direction") == "upload";
        item.download = route.at("direction") == "both" || route.at("direction") == "download";
        item.trigger = route.at("trigger");
        if (request.checkOnly)
        {
            if (!target.at("bindings").contains(edition))
            {
                continue;
            }
            item.upload = false;
        }
        if (!request.event.empty())
        {
            if (item.trigger != "changes" || !target.at("bindings").contains(edition))
            {
                continue;
            }
            if (request.event == "startup")
            {
                item.upload = false;
            }
        }
        item.remoteEdition =
            request.remoteEdition.empty() ? target.at("bindings").value(edition, "") : request.remoteEdition;
        item.automatic =
            (item.trigger == "retry" || item.trigger == "changes") && target.at("bindings").contains(edition);
        auto& scope = item.scope;
        scope.game = game;
        scope.edition = edition;
        scope.gameRevision = rows.Number(2);
        scope.steam = rows.Text(4);
        scope.installation = request.installation;
        for (const std::string module : {"sessions", "saves"})
        {
            if (!Includes(request.modules, module) || !Includes(route.at("scope"), module) ||
                (!item.upload && !item.download))
            {
                continue;
            }
            auto state = db.Prepare(
                "SELECT ticket,automatic,retry_after BETWEEN 1 AND unixepoch(),synced_at IS NOT NULL,"
                "dirty<>'{}',remote_edition FROM transfers WHERE remote_id=? AND edition_id=? AND module=?");
            state.Bind(1, remote);
            state.Bind(2, edition);
            state.Bind(3, module);
            const bool exists = state.Step();
            if ((request.selection == "unlinked" && exists && state.Number(3)) ||
                (request.selection == "changed" && (!exists || !state.Number(4))))
            {
                continue;
            }
            if (!request.tickets.empty())
            {
                const auto found = request.tickets.find(edition + "/" + module);
                if (found == request.tickets.end() || !exists || found->second != state.Text(0) ||
                    !state.Number(2) || (request.automatic && (!state.Number(1) || !item.automatic)))
                {
                    continue;
                }
                if (!state.Text(5).empty())
                {
                    item.remoteEdition = state.Text(5);
                }
            }
            item.tickets[module] = exists ? state.Text(0) : "";
            if (module == "sessions")
            {
                item.sessions = true;
            }
            else
            {
                item.saves = true;
                save::Guard(db, edition);
                scope.executable = FromUtf8(rows.Text(5));
            }
        }
        if (item.sessions || item.saves)
        {
            items.push_back(std::move(item));
        }
        else if (!group)
        {
            throw Error(5, "ROUTE_DENIED", "作品策略不允许此次同步");
        }
    }
    if ((precise && items.empty()) || (!request.games.empty() && seen != wanted))
    {
        throw Error(3, request.installation.empty() ? "GAME_NOT_FOUND" : "INSTALLATION_NOT_FOUND",
                    "找不到所选作品、版本或安装实例");
    }
    if (!request.tickets.empty() && items.empty())
    {
        throw Error(7, "PLAN_CHANGED", "待同步任务已变化");
    }
    auto& sources = target["sources"] = Sources(db, remote, items);
    if (!request.preview && !sources.empty())
    {
        for (const auto& edition : sources)
        {
            for (const auto& [source, type] : edition.items())
            {
                locks.try_emplace(source, db.File(), "remote-" + source);
            }
        }
        if (Sources(db, remote, items) != sources)
        {
            throw Error(7, "PLAN_CHANGED", "转发来源或授权已变化，请重新预览");
        }
    }
    return items;
}

std::string ReviewRecords(Database& db, const Json& target, const SelectionList& items,
                          const SyncRequest& request, const Json& remote)
{
    if (!request.preview && request.expectedState.empty())
    {
        return "";
    }
    Json state;
    state["target"] = target.at("id");
    state["policy"] = target.at("policy_state");
    state["bindings"] = target.at("bindings");
    state["sources"] = target.at("sources");
    state["remote"] = remote;
    state["installation"] = request.installation;
    state["remote_game"] = request.remoteGame;
    state["remote_edition"] = request.remoteEdition;
    state["selection"] = request.selection;
    state["collection"] = request.collection;
    state["games"] = request.games;
    state["edition"] = request.edition;
    state["modules"] = request.modules;
    for (const auto& item : items)
    {
        auto& entry = state["items"][item.scope.edition];
        entry["game"] = item.scope.game;
        entry["revision"] = item.scope.gameRevision;
        entry["modules"] = item.Modules();
        entry["upload"] = item.upload;
        entry["download"] = item.download;
        entry["trigger"] = item.trigger;
        const auto records = [&](const char* sql)
        {
            auto rows = db.Prepare(sql);
            rows.Bind(1, item.scope.edition);
            while (rows.Step())
            {
                auto& record = entry["records"][rows.Text(0)];
                record["revision"] = rows.Number(1);
                record["source"] = rows.Text(2);
                record["deleted_by"] = rows.Text(3);
            }
        };
        if (item.sessions)
        {
            records("SELECT id,revision,source_remote,deleted_by FROM sessions WHERE edition_id=? AND "
                    "state<>'running'");
        }
        if (item.saves)
        {
            records("SELECT id,revision,source_remote,'' FROM snapshots WHERE edition_id=?1 UNION ALL "
                    "SELECT id,revision,source_remote,deleted_by FROM snapshot_removals WHERE edition_id=?1");
        }
    }
    const auto digest = Digest(state.dump());
    if (!request.expectedState.empty() && request.expectedState != digest)
    {
        throw Error(7, "PLAN_CHANGED", "同步范围、策略或记录已变化，请重新预览");
    }
    return digest;
}

void Finish(Database& db, const Json& target, const SelectionList& items, const SyncRequest& request,
            const Error* failure)
{
    if (request.preview || request.privateRevision || (failure && automation::Delegated()))
    {
        return;
    }
    for (const auto& item : items)
    {
        // 仅下载时可为同一作品登记远端的其他版本，原本机版本仍未建立关联。
        if (!failure && item.error.empty() && item.result.at("remote_edition") == "")
        {
            continue;
        }
        for (const auto& [module, ticket] : item.tickets)
        {
            const auto code = item.error.empty() && failure ? failure->code : item.error;
            if ((request.checkOnly || (request.event == "startup" && module == "saves")) && code.empty())
            {
                if (item.result.contains("range") && item.result.at("range").contains(module))
                {
                    auto pending =
                        db.Prepare("INSERT INTO transfers(remote_id,edition_id,module,incoming,fork) "
                                   "VALUES(?,?,?,?,?) ON CONFLICT(remote_id,edition_id,module) "
                                   "DO UPDATE SET incoming=excluded.incoming,fork=excluded.fork,"
                                   "error=CASE WHEN attempts=0 THEN '' ELSE error END");
                    pending.Bind(1, target.at("id").get<std::string>());
                    pending.Bind(2, item.scope.edition);
                    pending.Bind(3, module);
                    pending.Bind(4, item.result.at("range").at(module).at("download").get<std::int64_t>());
                    pending.Bind(5, module == "saves" && item.result.value("fork", false));
                    pending.Step();
                }
                continue;
            }
            if (request.checkOnly)
            {
                auto error = db.Prepare("UPDATE transfers SET error=? WHERE remote_id=? AND edition_id=? AND "
                                        "module=? AND retry_after=0 AND attempts=0");
                error.Bind(1, code);
                error.Bind(2, target.at("id").get<std::string>());
                error.Bind(3, item.scope.edition);
                error.Bind(4, module);
                error.Step();
                continue;
            }
            // 启动检查不能消费原有待上传票据。事件本身由后台单独退避。
            if (!request.event.empty() && (failure || (!ticket.empty() && !item.upload)))
            {
                continue;
            }
            const bool retry =
                failure && failure->retryable && item.error.empty() && request.remoteGame.empty();
            // 只确认传输开始时的票据。后续改动及其排队时间不能被旧请求覆盖。
            auto update = db.Prepare(R"sql(
                INSERT INTO transfers(remote_id,edition_id,module,remote_edition,error,attempts,retry_after,
                    automatic,ticket,synced_at,incoming,fork)
                VALUES(?1,?2,?3,?4,?5,?5<>'',CASE WHEN ?6 THEN unixepoch()+5 ELSE 0 END,?7,?8,
                       CASE WHEN ?5='' THEN unixepoch() END,CASE WHEN ?5='' THEN 0 END,?10)
                ON CONFLICT(remote_id,edition_id,module) DO UPDATE SET
                  remote_edition=?4,error=?5,attempts=CASE WHEN ?5='' THEN 0 ELSE attempts+1 END,
                  retry_after=CASE WHEN ?6 THEN unixepoch()+min(3600,5 << min(10,attempts)) ELSE 0 END,
                  automatic=?7,ticket=?8,synced_at=coalesce(excluded.synced_at,synced_at),
                  incoming=coalesce(excluded.incoming,incoming),
                  dirty=CASE WHEN ?5='' AND ?11 THEN '{}' ELSE dirty END,
                  fork=CASE WHEN ?5='' THEN ?10 ELSE fork END
                WHERE ticket=?9
            )sql");
            update.Bind(1, target.at("id").get<std::string>());
            update.Bind(2, item.scope.edition);
            update.Bind(3, module);
            update.Bind(4, item.remoteEdition);
            update.Bind(5, code);
            update.Bind(6, retry);
            update.Bind(7, retry && item.automatic);
            update.Bind(8, retry ? NewId() : "");
            update.Bind(9, ticket);
            update.Bind(10, module == "saves" && item.result.is_object() && item.result.value("fork", false));
            update.Bind(11, item.upload);
            update.Step();
        }
    }
}
} // namespace sync

Result<Sync::Json> Sync::Status(const std::string& remote) const
{
    if (!std::filesystem::exists(file_))
    {
        return Json::array();
    }
    return storage::Invoke(
        file_, Access::Read,
        [&](Database& db)
        {
            auto result = Json::array();
            auto rows = db.Prepare(R"sql(
            SELECT r.name,r.id,r.options,g.id,g.title,e.id,e.name,b.remote_game,b.remote_edition
            FROM remotes r CROSS JOIN editions e JOIN games g ON g.id=e.game_id
            LEFT JOIN sync_bindings b ON b.edition_id=e.id AND b.remote_id=r.id
            WHERE (?1='' OR r.name=?1) AND g.deleted_at IS NULL AND g.hidden=0 ORDER BY r.name,g.title,e.name
        )sql");
            rows.Bind(1, remote);
            while (rows.Step())
            {
                auto& item = result.emplace_back();
                item["remote"] = rows.Text(0);
                item["game_id"] = rows.Text(3);
                item["title"] = rows.Text(4);
                item["edition_id"] = rows.Text(5);
                item["edition"] = rows.Text(6);
                item["remote_game"] = rows.Text(7);
                item["remote_edition"] = rows.Text(8);
                const auto policy =
                    sync::RoutePolicy(db, rows.Text(1), rows.Text(3), Json::parse(rows.Text(2)));
                for (const std::string module : {"sessions", "saves"})
                {
                    auto& info = item[module];
                    auto state = db.Prepare("SELECT synced_at,error,(SELECT count(*) FROM "
                                            "json_each(dirty)),incoming,fork,retry_after,automatic "
                                            "FROM transfers WHERE remote_id=? AND edition_id=? AND module=?");
                    state.Bind(1, rows.Text(1));
                    state.Bind(2, rows.Text(5));
                    state.Bind(3, module);
                    const bool found = state.Step();
                    const auto error = found ? state.Text(1) : "";
                    const bool enabled =
                        policy.at("direction") != "disabled" && sync::Includes(policy.at("scope"), module);
                    info["last_sync"] = found && state.Number(0) ? Json(state.Number(0)) : Json(nullptr);
                    info["error"] = error;
                    info["error_message"] = sync::SyncHint(error);
                    info["upload"] = found && policy.at("direction") != "download" ? state.Number(2) : 0;
                    info["download"] =
                        found && !state.Text(3).empty() ? Json(state.Number(3)) : Json(nullptr);
                    info["automatic"] = found && state.Number(6) != 0;
                    info["state"] = !enabled ? "disabled"
                                    : error.starts_with("IDENTITY_") || error == "BINDING_CONFLICT"
                                        ? "identity_conflict"
                                    : !error.empty()               ? "failed"
                                    : found && state.Number(4)     ? "fork"
                                    : info.at("upload") != 0       ? "pending_upload"
                                    : found && state.Number(3) > 0 ? "pending_download"
                                    : found && state.Number(0)     ? "synced"
                                                                   : "unlinked";
                }
            }
            return result;
        });
}
} // namespace atri
