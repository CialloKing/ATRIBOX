#include "application/save_internal.hpp"
#include "application/store.hpp"
#include "application/sync.hpp"
#include "application/sync_internal.hpp"
#include "sync/repository.hpp"
#include "sync/storage.hpp"

namespace atri
{
using namespace storage;
namespace sync
{
Sync::Json Target(Database& db, const std::string& name)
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
    result["pending"] = Sync::Json::array();
    auto queued =
        db.Prepare("SELECT installation_id,attempts,retry_after,error FROM transfers WHERE remote_id=?");
    queued.Bind(1, row.Text(0));
    while (queued.Step())
    {
        Sync::Json item;
        item["installation_id"] = queued.Text(0);
        item["attempts"] = queued.Number(1);
        item["retry_after"] = queued.Number(2);
        item["error"] = queued.Text(3);
        result["pending"].push_back(item);
    }
    auto bindings = db.Prepare("SELECT edition_id,remote_edition FROM sync_bindings WHERE remote_id=?");
    bindings.Bind(1, row.Text(0));
    result["bindings"] = Sync::Json::object();
    while (bindings.Step())
    {
        result["bindings"][bindings.Text(0)] = bindings.Text(1);
    }
    return result;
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
                          result.push_back(sync::Target(db, rows.Text(0)));
                      }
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
} // namespace atri
