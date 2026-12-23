#include "application/sync_internal.hpp"
#include "sync/snapshots.hpp"

#include <algorithm>
#include <set>

namespace atri::sync
{
namespace
{
using Ids = std::set<std::string>;

struct History
{
    Index parents;
    Ids tips;
    Ids local;
};

History ReadHistory(Database& db, const Mapping& mapping, const Archive& archive, const std::string& head)
{
    History history;
    for (const auto& [id, row] : archive.snapshots)
    {
        if (row.at("edition_id") == mapping.remoteEdition)
        {
            if (!archive.omitted.contains(id))
            {
                history.tips.insert(id);
            }
            history.parents[id] = row.at("parent_id").get<std::string>();
        }
    }
    // 已淘汰的中间快照仍可证明祖先关系，不能按两台设备的时钟推断先后。
    for (const auto* records : {&archive.expired, &archive.deleted})
    {
        for (const auto& [id, row] : records->items())
        {
            if (row.at("edition_id") == mapping.remoteEdition)
            {
                history.parents[id] = row.at("parent_id").get<std::string>();
            }
        }
    }
    // 删除末端后，最近的仍可用祖先重新成为末端。只从仍在时间线上的快照向上排除。
    for (const auto& [id, row] : archive.snapshots)
    {
        if (row.at("edition_id") != mapping.remoteEdition || archive.omitted.contains(id))
        {
            continue;
        }
        auto parent = history.parents.at(id);
        std::size_t steps = 0;
        while (history.parents.contains(parent) &&
               (!archive.snapshots.contains(parent) || archive.omitted.contains(parent)))
        {
            Require(++steps <= history.parents.size());
            parent = history.parents.at(parent);
        }
        history.tips.erase(parent);
    }
    auto rows = db.Prepare(
        "SELECT id,json_extract(manifest,'$.parent_id'),manifest FROM snapshots WHERE edition_id=?1 "
        "UNION ALL SELECT id,parent_id,'' FROM snapshot_removals WHERE edition_id=?1");
    rows.Bind(1, mapping.edition);
    while (rows.Step())
    {
        const auto [it, inserted] = history.parents.emplace(rows.Text(0), rows.Text(1));
        if (!inserted && it->second != rows.Text(1))
        {
            throw Error(7, "SNAPSHOT_CONFLICT", "相同快照的父记录不一致，已停止进度检查");
        }
        if (archive.snapshots.contains(rows.Text(0)) && !rows.Text(2).empty())
        {
            auto local = Json::parse(rows.Text(2));
            local["game_id"] = mapping.remoteGame;
            local["edition_id"] = mapping.remoteEdition;
            if (archive.snapshots.at(rows.Text(0)) != local)
            {
                throw Error(7, "SNAPSHOT_CONFLICT", "同一快照在两端的内容不一致");
            }
        }
    }
    for (auto id = head; !id.empty(); id = Lookup(history.parents, id))
    {
        Require(history.local.insert(id).second);
    }
    return history;
}

std::string CommonBase(const History& history, std::string id)
{
    std::size_t steps = 0;
    while (!id.empty() && !history.local.contains(id))
    {
        Require(steps++ <= history.parents.size());
        id = Lookup(history.parents, id);
    }
    return id;
}

Json Compare(const History& history, const Archive& archive, const save::Scope& scope,
             const std::string& head, const Json& current, bool dirty)
{
    Json result;
    result["head_id"] = head;
    result["local_changed"] = dirty;
    auto& choices = result["choices"] = Json::array();
    const auto layout = save::Layout(scope);
    for (const auto& id : history.tips)
    {
        const auto& row = archive.snapshots.at(id);
        const auto base = CommonBase(history, id);
        const bool compatible = row.at("roots") == layout;
        const bool same = compatible && row.at("entries") == current;
        const bool newer = (!head.empty() && head == base && !dirty) || (head.empty() && current.empty());
        auto& choice = choices.emplace_back();
        choice["id"] = id;
        choice["device_id"] = row.at("device_id");
        choice["created_at"] = row.at("created_at");
        choice["seconds"] = row.at("seconds");
        choice["size"] = row.at("size");
        choice["base_id"] = base;
        choice["state"] = !compatible  ? "incompatible"
                          : same       ? "current"
                          : base == id ? "local_ahead"
                          : newer      ? "remote_ahead"
                                       : "diverged";
        choice["selectable"] = compatible && !same && base != id;
        if (compatible)
        {
            choice["changes"] = save::Changes(current, row.at("entries"));
        }
    }
    if (choices.empty())
    {
        result["state"] = "no_remote";
    }
    else if (choices.size() == 1)
    {
        result["state"] = choices.front().at("state");
    }
    else
    {
        result["state"] = "diverged";
    }
    return result;
}
} // namespace

Json Progress(Database& db, const save::Scope& scope, const Json& target, const SyncRequest& request,
              const Mapping& mapping, Archive& archive, const Json& revision,
              const std::function<void()>& download)
{
    save::CheckStopped(db, scope);
    const auto file = db.File();
    const auto head = save::CurrentSnapshot(db, scope.edition);
    const auto current = save::Capture(save::Objects(file), scope, false);
    bool dirty = !current.empty();
    if (!head.empty())
    {
        const auto previous = save::Snapshot(db, head);
        dirty = previous.at("roots") != save::Layout(scope) || previous.at("entries") != current;
    }
    const auto history = ReadHistory(db, mapping, archive, head);
    auto result = Compare(history, archive, scope, head, current, dirty);
    result["remote"] = request.remote;
    result["remote_edition"] = mapping.remoteEdition;
    result["installation_id"] = scope.installation;
    result["edition_id"] = scope.edition;
    result["game_id"] = scope.game;
    Json review;
    review["source"] = revision;
    review["rules"] = save::Describe(scope);
    review["head"] = head;
    review["files"] = current;
    result["sync_state"] = ReviewState(db, scope, target, request, review);
    result["dry_run"] = request.preview;
    if (request.preview)
    {
        return result;
    }
    const auto& choices = result.at("choices");
    const bool selected =
        std::ranges::any_of(choices,
                            [&](const Json& choice)
                            {
                                return choice.at("id") == request.tag && choice.at("selectable").get<bool>();
                            });
    if (!selected)
    {
        throw Error(7, "PROGRESS_NOT_SELECTABLE", "只能选择已核对的较新进度或兼容的分叉路线");
    }
    // 仅取回所选末端，绝不在启动前合并会话或向目标发布本机进度。
    download();
    save::CheckStopped(db, scope);
    RestoreRequest restore;
    restore.confirmed = true;
    restore.installation = scope.installation;
    restore.snapshot = request.tag;
    {
        Transaction tx(db);
        storage::Find(db, scope.game, scope.gameRevision);
        save::Guard(db, scope.edition);
        if (save::CurrentSnapshot(db, scope.edition) != head)
        {
            throw Error(7, "PLAN_CHANGED", "当前快照已变化，请重新核对进度");
        }
        if (!head.empty() && result.at("state") == "diverged")
        {
            // 选择另一条路线后，原来的本机自动快照也要免于后续的数量淘汰。
            auto protect =
                db.Prepare("UPDATE snapshots SET locked=1,revision=revision+1 WHERE id=? AND locked=0");
            protect.Bind(1, head);
            protect.Step();
        }
        archive.retained.at(request.tag)["locked"] = true;
        SaveSnapshots(db, mapping, archive, request.tag, target.at("id"));
        RecordSnapshotSync(db, target.at("id"), mapping.remoteEdition, archive, request.tag);
        // 恢复计划必须使用检查时的本机内容，否则下载期间产生的新进度会被当作已确认。
        const auto desired = save::Snapshot(db, request.tag);
        restore.plan = save::RestoreReview(scope, head, current, desired).at("plan").get<std::string>();
        tx.Commit();
    }
    const auto applied = Saves(file).Restore(restore);
    if (const auto* error = std::get_if<Error>(&applied))
    {
        throw *error;
    }
    const auto& restored = std::get<Json>(applied);
    result["current_id"] = restored.at("current_id");
    result["previous_id"] = restored.at("previous_id");
    return result;
}
} // namespace atri::sync

namespace atri
{
Result<Sync::Json> Sync::ProgressTargets(const std::string& installation) const
{
    return save::Apply(file_, Access::Read,
                       [&](Database& db)
                       {
                           const auto scope = save::Load(db, file_, installation, false);
                           auto result = Json::array();
                           // 启动本身不代表隐私授权。未关联版本、Steam 和无规则的实例不触发远端访问。
                           if (!scope.revision || !scope.steam.empty())
                           {
                               return result;
                           }
                           auto rows = db.Prepare(R"sql(
            SELECT r.name FROM remotes r JOIN sync_bindings b ON b.remote_id=r.id
             JOIN editions e ON e.id=b.edition_id JOIN games g ON g.id=e.game_id
             WHERE b.edition_id=? AND g.hidden=0 ORDER BY r.name
        )sql");
                           rows.Bind(1, scope.edition);
                           while (rows.Step())
                           {
                               const auto target = sync::Target(db, rows.Text(0));
                               auto options = target.at("options");
                               if (target.at("kind") != "git")
                               {
                                   options = sync::RoutePolicy(db, target.at("id"), scope.game, options);
                               }
                               const auto direction = options.value("direction", "both");
                               if (direction == "disabled" || direction == "upload" ||
                                   options.value("scope", "both") == "sessions")
                               {
                                   continue;
                               }
                               auto& entry = result.emplace_back();
                               entry["name"] = target.at("name");
                               entry["trigger"] = options.value("trigger", "normal");
                               entry["policy_state"] = target.at("policy_state");
                           }
                           return result;
                       });
}
} // namespace atri
