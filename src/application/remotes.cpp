#include "application/automation_internal.hpp"
#include "application/save_internal.hpp"
#include "application/store.hpp"
#include "application/sync.hpp"
#include "application/sync_internal.hpp"
#include "sync/repository.hpp"
#include "sync/storage.hpp"
#include <algorithm>

namespace atri
{
using namespace storage;

void storage::QueueChange(Database& db, const std::string& edition, const std::string& domain,
                          const std::string& record)
{
    if (automation::Delegated())
    {
        return;
    }
    // 待办随记录一起提交。新票据避免清除传输期间的修改，同一条记录反复修改只计一次。
    auto queue = db.Prepare(R"sql(
        INSERT INTO transfers(remote_id,edition_id,module,remote_edition,retry_after,automatic,ticket,dirty)
        SELECT r.id,e.id,?2,b.remote_edition,
               CASE WHEN json_extract(r.options,'$.trigger')='changes' AND coalesce(l.trigger,'inherit')='inherit'
                    THEN unixepoch()+3 ELSE 0 END,
               json_extract(r.options,'$.trigger')='changes' AND coalesce(l.trigger,'inherit')='inherit',
               ?3,json_object(?4,1)
          FROM sync_bindings b JOIN remotes r ON r.id=b.remote_id
          JOIN editions e ON e.id=b.edition_id JOIN games g ON g.id=e.game_id
          LEFT JOIN sync_routes l ON l.remote_id=r.id AND l.game_id=g.id
         WHERE e.id=?1 AND g.hidden=0 AND g.deleted_at IS NULL
           AND (l.remote_id IS NULL OR (l.direction IN ('both','upload') AND l.scope IN ('both',?2)))
           AND json_extract(r.options,'$.direction') IN ('both','upload')
           AND json_extract(r.options,'$.scope') IN ('both',?2)
        ON CONFLICT(remote_id,edition_id,module) DO UPDATE SET ticket=excluded.ticket,
          dirty=json_patch(dirty,excluded.dirty),
          automatic=CASE WHEN error='' THEN excluded.automatic ELSE automatic END,
          retry_after=CASE WHEN error='' THEN excluded.retry_after ELSE retry_after END
    )sql");
    queue.Bind(1, edition);
    queue.Bind(2, domain);
    queue.Bind(3, NewId());
    queue.Bind(4, record);
    queue.Step();
}

namespace sync
{
namespace
{
std::string PolicyState(const std::string& id, std::int64_t keep, const Json& options)
{
    Json policy;
    policy["id"] = id;
    policy["keep"] = keep;
    policy["direction"] = options.value("direction", "both");
    policy["scope"] = options.value("scope", "both");
    policy["trigger"] = options.value("trigger", "normal");
    policy["encrypt"] = options.value("encrypt", "none");
    return Digest(policy.dump());
}

Json LatestTransfer(Database& db, const std::string& remote)
{
    // 批次可能包含多个作品，任一作品不可见时不展示该批次的状态和时间。
    auto row = db.Prepare(R"sql(
        SELECT finished_at,retries,error FROM transfer_history h
        WHERE remote_id=? AND NOT EXISTS(
            SELECT 1 FROM json_each(h.games) WHERE value IN private_ids
                OR value IN (SELECT id FROM games WHERE deleted_at IS NOT NULL)
        )
        ORDER BY finished_at DESC,rowid DESC LIMIT 1
    )sql");
    row.Bind(1, remote);
    if (!row.Step())
    {
        return nullptr;
    }
    Json result;
    result["finished_at"] = row.Number(0);
    result["retries"] = row.Number(1);
    result["error"] = row.Text(2);
    result["ok"] = row.Text(2).empty();
    return result;
}
} // namespace

Sync::Json Target(Database& db, const std::string& name, bool internal)
{
    auto row = db.Prepare("SELECT id,kind,location,repository_id,keep,options FROM remotes WHERE name=?");
    row.Bind(1, name);
    if (!row.Step())
    {
        throw Error(3, "REMOTE_NOT_FOUND", "未找到指定同步目标");
    }
    Sync::Json result;
    result["id"] = row.Text(0);
    result["name"] = name;
    result["kind"] = row.Text(1);
    result["url"] = row.Text(2);
    result["repository_id"] = row.Text(3);
    result["keep"] = row.Number(4);
    result["options"] = Sync::Json::parse(row.Text(5));
    auto& options = result.at("options");
    const bool git = row.Text(1) == "git";
    const bool hasKey = options.contains("key_file");
    if (!options.contains("encrypt") || !options.at("encrypt").is_string() ||
        !ValidEncryption(options.at("encrypt"), git) || hasKey != (options.at("encrypt") != "none") ||
        (hasKey && (!options.at("key_file").is_string() || options.at("key_file") == "" ||
                    !options.contains("credential") || !options.at("credential").is_string())))
    {
        throw Error(11, "INVALID_REMOTE", "目标加密设置无效");
    }
    CheckPolicy(options.at("direction"), options.at("scope"), options.at("trigger"));
    result["policy_state"] = PolicyState(row.Text(0), row.Number(4), options);
    if (!internal)
    {
        result["options"].erase("key_file");
        result["options"].erase("credential");
    }
    result["pending"] = Sync::Json::array();
    auto queued = db.Prepare(R"sql(
        SELECT t.edition_id,attempts,retry_after,error,automatic,module,g.id
        FROM transfers t JOIN editions e ON e.id=t.edition_id JOIN games g ON g.id=e.game_id
        WHERE t.remote_id=? AND t.retry_after>0 AND g.hidden=0 AND g.deleted_at IS NULL
    )sql");
    queued.Bind(1, row.Text(0));
    while (queued.Step())
    {
        Sync::Json item;
        item["edition_id"] = queued.Text(0);
        item["module"] = queued.Text(5);
        item["game_id"] = queued.Text(6);
        item["attempts"] = queued.Number(1);
        item["retry_after"] = queued.Number(2);
        item["error"] = queued.Text(3);
        item["automatic"] = queued.Number(4) != 0;
        result["pending"].push_back(item);
    }
    auto bindings = db.Prepare(
        "SELECT edition_id,remote_edition FROM sync_bindings WHERE remote_id=? "
        "AND edition_id IN (SELECT e.id FROM editions e JOIN accessible_games g ON g.id=e.game_id)");
    bindings.Bind(1, row.Text(0));
    result["bindings"] = Sync::Json::object();
    while (bindings.Step())
    {
        result["bindings"][bindings.Text(0)] = bindings.Text(1);
    }
    return result;
}

std::vector<SyncRequest> DueRetries(Database& db, const std::vector<std::string>& names,
                                    const SyncRequest& request, bool automatic)
{
    auto rows = db.Prepare(R"sql(
        SELECT r.name,t.edition_id,t.module,r.id,r.keep,r.options,t.ticket,g.id,t.remote_edition
        FROM transfers t JOIN remotes r ON r.id=t.remote_id
        JOIN editions e ON e.id=t.edition_id JOIN games g ON g.id=e.game_id
        WHERE t.retry_after>0 AND t.retry_after<=unixepoch() AND (NOT ? OR t.automatic=1)
          AND g.hidden=0 AND g.deleted_at IS NULL ORDER BY r.name,t.retry_after
    )sql");
    rows.Bind(1, automatic);
    std::vector<SyncRequest> pending;
    while (rows.Step())
    {
        if (!names.empty() && std::find(names.begin(), names.end(), rows.Text(0)) == names.end())
        {
            continue;
        }
        const auto options = Json::parse(rows.Text(5));
        const auto route = RoutePolicy(db, rows.Text(3), rows.Text(7), options);
        if (route.at("direction") == "disabled" ||
            (route.at("scope") != "both" && route.at("scope") != rows.Text(2)) ||
            (automatic && (route.at("trigger") != "retry" && route.at("trigger") != "changes")) ||
            (names.empty() && route.at("trigger") == "manual"))
        {
            continue;
        }
        if (pending.empty() || pending.back().remote != rows.Text(0))
        {
            auto& next = pending.emplace_back(request);
            next.expectedTarget = rows.Text(3);
            next.expectedPolicy = PolicyState(next.expectedTarget, rows.Number(4), options);
            next.remote = rows.Text(0);
            next.automatic = automatic;
        }
        pending.back().tickets.emplace(rows.Text(1) + "/" + rows.Text(2), rows.Text(6));
    }
    return pending;
}
} // namespace sync

Sync::Sync(std::filesystem::path database) : file_(std::move(database))
{
}

Result<Sync::Json> Sync::Add(const std::string& name, const std::string& url, int keep, bool confirmed,
                             const RemoteOptions& options) const
{
    if (!confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请确认这是独立的私人同步目标");
    }
    if (keep < 1 || keep > 10000)
    {
        return Error(2, "INVALID_RETENTION", "保留数量应为 1 到 10000");
    }
    return Invoke(file_, Access::Create,
                  [&](Database& db)
                  {
                      Json settings = Json::object();
                      const auto location = sync::Location(file_, url, options, settings);
                      const auto title = RequireText(name);
                      Transaction tx(db);
                      auto insert = db.Prepare("INSERT INTO remotes(id,name,kind,location,keep,options) "
                                               "VALUES(?,?,?,?,?,?) ON CONFLICT DO NOTHING");
                      insert.Bind(1, NewId());
                      insert.Bind(2, title);
                      insert.Bind(3, options.kind);
                      insert.Bind(4, location);
                      insert.Bind(5, keep);
                      insert.Bind(6, settings.dump());
                      insert.Step();
                      if (!db.Changes())
                      {
                          throw Error(7, "REMOTE_EXISTS", "同步目标名称或地址重复");
                      }
                      auto result = sync::Target(db, title);
                      tx.Commit();
                      return result;
                  });
}

Result<Sync::Json> Sync::List() const
{
    if (!std::filesystem::exists(file_))
    {
        return Json::array();
    }
    return Invoke(file_, Access::Read,
                  [](Database& db)
                  {
                      auto result = Json::array();
                      auto rows = db.Prepare("SELECT name FROM remotes ORDER BY name");
                      while (rows.Step())
                      {
                          auto target = sync::Target(db, rows.Text(0));
                          target["last_transfer"] = sync::LatestTransfer(db, target.at("id"));
                          result.push_back(std::move(target));
                      }
                      return result;
                  });
}

Result<Sync::Json> Sync::Configure(const std::string& name, const RemotePolicy& policy, bool confirmed) const
{
    if (!confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请确认此目标的同步策略");
    }
    if (policy.keep < 0 || policy.keep > 10000 ||
        (!policy.keep && policy.direction.empty() && policy.scope.empty() && policy.trigger.empty()))
    {
        return Error(2, "INVALID_ARGUMENT", "请指定方向、范围、触发方式或保留数量（1 到 10000）");
    }
    return Invoke(
        file_, Access::Write,
        [&](Database& db)
        {
            Transaction tx(db);
            const auto target = sync::Target(db, name, true);
            const auto id = target.at("id").get<std::string>();
            save::ScopeLock lock(file_, "remote-" + id);
            if (!policy.expectedPolicy.empty() && target.at("policy_state") != policy.expectedPolicy)
            {
                throw Error(7, "PLAN_CHANGED", "同步目标或策略已改变，请重新核对");
            }
            // 断线时也能停用。保留密钥引用、仓库身份、版本绑定和已确认批次。
            auto options = target.at("options");
            const auto update = [&](const char* key, const std::string& value)
            {
                if (!value.empty())
                {
                    options[key] = value;
                }
            };
            update("direction", policy.direction);
            update("scope", policy.scope);
            update("trigger", policy.trigger);
            sync::CheckPolicy(options.at("direction"), options.at("scope"), options.at("trigger"));
            auto write = db.Prepare("UPDATE remotes SET options=?, keep=? WHERE id=?");
            write.Bind(1, options.dump());
            write.Bind(2, policy.keep ? policy.keep : target.at("keep").get<int>());
            write.Bind(3, id);
            write.Step();
            if (options != target.at("options") || (policy.keep && policy.keep != target.at("keep")))
            {
                // 修改范围后，旧队列只能由用户重新确认，切回原策略也不能复活授权。
                auto pause = db.Prepare("UPDATE transfers SET automatic=0 WHERE remote_id=?");
                pause.Bind(1, id);
                pause.Step();
            }
            auto result = sync::Target(db, name);
            tx.Commit();
            return result;
        });
}

Result<Sync::Json> Sync::Remove(const std::string& name, bool confirmed) const
{
    if (!confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请确认解除本地同步目标和版本关联");
    }
    return Invoke(file_, Access::Write,
                  [&](Database& db)
                  {
                      Transaction tx(db);
                      auto result = sync::Target(db, name);
                      save::ScopeLock lock(file_, "remote-" + result.at("id").get<std::string>());
                      auto remove = db.Prepare("DELETE FROM remotes WHERE name=?");
                      remove.Bind(1, name);
                      remove.Step();
                      result["remote_deleted"] = false;
                      tx.Commit();
                      return result;
                  });
}
Result<Sync::Json> Sync::Batch(const std::vector<std::string>& names, const SyncRequest& request,
                               bool retry) const
{
    if (!request.preview && !request.confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先核对批次和目标，再确认同步");
    }
    if (request.progress || !request.tag.empty() || request.pushGame || !request.gameBatch.empty() ||
        (!retry && names.empty()))
    {
        return Error(2, "INVALID_BATCH", "批量同步仅支持普通记录");
    }
    std::vector<SyncRequest> pending;
    if (retry)
    {
        auto tasks = Invoke(file_, Access::Read,
                            [&](Database& db)
                            {
                                return sync::DueRetries(db, names, request, false);
                            });
        if (const auto* failure = std::get_if<Error>(&tasks))
        {
            return *failure;
        }
        pending = std::get<std::vector<SyncRequest>>(std::move(tasks));
    }
    else
    {
        for (const auto& name : names)
        {
            auto next = request;
            next.remote = name;
            pending.push_back(next);
        }
    }
    Json summary;
    auto& items = summary["items"] = Json::array();
    std::size_t failed = 0;
    for (const auto& item : pending)
    {
        auto response = Run(item);
        Json row;
        row["remote"] = item.remote;
        row["installation_id"] = item.installation;
        if (const auto* error = std::get_if<Error>(&response))
        {
            ++failed;
            row["ok"] = false;
            row["error"]["code"] = error->code;
            row["error"]["retryable"] = error->retryable;
            row["error"]["exit_code"] = error->exit_code;
        }
        else
        {
            row["ok"] = true;
            row["data"] = std::get<Json>(std::move(response));
        }
        items.push_back(std::move(row));
    }
    summary["failed"] = failed;
    return summary;
}
} // namespace atri
