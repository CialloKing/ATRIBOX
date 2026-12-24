#include "application/devices.hpp"
#include "application/save_internal.hpp"
#include "platform/process.hpp"

#include <algorithm>

namespace atri
{
namespace
{
using Json = nlohmann::json;

Json List(Database& db)
{
    auto rows = db.Prepare(R"sql(
        SELECT d.id,d.name,d.active,count(g.id)
        FROM devices d LEFT JOIN installations i ON i.device_id=d.id
        LEFT JOIN editions e ON e.id=i.edition_id
        LEFT JOIN games g ON g.id=e.game_id AND g.hidden=0 AND g.deleted_at IS NULL
        GROUP BY d.id ORDER BY d.active DESC,d.name,d.id
    )sql");
    Json result;
    auto& items = result["devices"] = Json::array();
    while (rows.Step())
    {
        Json item;
        item["id"] = rows.Text(0);
        item["name"] = rows.Text(1);
        item["active"] = rows.Number(2) != 0;
        item["installations"] = rows.Number(3);
        if (rows.Number(2))
        {
            result["current_id"] = rows.Text(0);
        }
        items.push_back(std::move(item));
    }
    return result;
}

std::string Name(Database& db, const DeviceRequest& request)
{
    auto name = storage::RequireText(request.name);
    if (name.size() > 256 || name.find_first_of("\r\n\t") != name.npos)
    {
        throw Error(2, "INVALID_DEVICE_NAME", "设备名称需要在一行内，不超过 256 字节");
    }
    auto used = db.Prepare("SELECT 1 FROM devices WHERE name=? AND id<>?");
    used.Bind(1, name);
    used.Bind(2, request.action == "rename" ? request.id : "");
    if (used.Step())
    {
        throw Error(7, "DEVICE_NAME_CONFLICT", "该设备名称已存在");
    }
    return name;
}

void CheckIdle(Database& db)
{
    if (db.Prepare("SELECT 1 FROM restore_journal LIMIT 1").Step())
    {
        throw Error(7, "RECOVERY_REQUIRED", "请先完成存档恢复再切换设备");
    }
    if (db.Prepare("SELECT 1 FROM tasks WHERE state IN ('queued','running') LIMIT 1").Step())
    {
        throw Error(13, "TASK_BUSY", "请先等待任务结束或暂停任务", true);
    }
    if (db.Prepare(R"sql(
        SELECT 1 FROM sessions WHERE state='running'
        UNION ALL SELECT 1 FROM local_installations WHERE unixepoch()-launch_requested BETWEEN 0 AND 59
        UNION ALL SELECT 1 FROM save_rules WHERE activity<>'idle'
    )sql")
            .Step())
    {
        throw Error(10, "GAME_RUNNING", "请在原设备上结束启动交接、会话与自动备份");
    }
    const auto running = RunningPrograms(storage::ReadPrograms(db), true);
    if (const auto* error = std::get_if<Error>(&running))
    {
        throw *error;
    }
    if (!std::get<ProcessGroups>(running).empty())
    {
        throw Error(10, "GAME_RUNNING", "请先关闭游戏再切换设备");
    }
}

Json Select(Database& db, Transaction& tx, const std::string& id)
{
    // 后台会缓存进程路径和目录监听，必须在切换前退出。启动、备份、恢复使用同一组版本锁。
    std::optional<save::ScopeLock> worker;
    try
    {
        worker.emplace(db.File(), "device.worker");
    }
    catch (const Error& error)
    {
        if (error.code == "SAVE_BUSY")
        {
            throw Error(13, "WORKER_BUSY", "请先停止当前档案的后台，再切换设备", true);
        }
        throw;
    }
    std::vector<std::unique_ptr<save::ScopeLock>> locks;
    auto editions = db.Prepare("SELECT DISTINCT edition_id FROM local_installations");
    while (editions.Step())
    {
        locks.push_back(std::make_unique<save::ScopeLock>(db.File(), editions.Text(0)));
    }
    CheckIdle(db);
    db.Execute("UPDATE devices SET active=0 WHERE active=1");
    auto select = db.Prepare("UPDATE devices SET active=1 WHERE id=?");
    select.Bind(1, id);
    select.Step();
    // 设备切换不能把本机的目录授权、站点令牌关联或程序信任交给另一台机器。
    db.Execute(R"sql(
        UPDATE grants SET revoked=1 WHERE revoked=0;
        UPDATE approvals SET state='denied',preview='{}' WHERE state IN ('pending','approved');
        DELETE FROM private_sync;
        DELETE FROM bangumi_account;
        UPDATE transfers SET automatic=0 WHERE automatic=1;
        DELETE FROM sync_events;
        UPDATE remotes SET options=json_set(options,'$.trigger','normal','$.startup','off','$.shutdown','off',
            '$.interval','off','$.game_exit','off','$.changes','both') WHERE json_extract(options,'$.trigger') IN ('retry','changes');
        UPDATE launch_presets SET approval='' WHERE installation_id IN (SELECT id FROM local_installations);
        UPDATE installations SET default_preset='direct',launch_requested=0 WHERE device_id=(SELECT id FROM current_device);
    )sql");
    auto result = List(db);
    tx.Commit();
    return result;
}
} // namespace

Result<nlohmann::json> Devices(const std::filesystem::path& file, const DeviceRequest& request)
{
    const auto& action = request.action;
    const bool list = action == "list";
    if (!list && action != "create" && action != "rename" && action != "select")
    {
        return Error(2, "INVALID_ARGUMENT", "未知设备操作");
    }
    if (!list && (request.preview == request.confirmed || (request.preview && action != "select")))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请确认设备身份变更");
    }
    const auto access = list || request.preview ? Access::Read : Access::Write;
    storage::LocalProcessing local(file);
    return storage::Invoke(file, access,
                           [&](Database& db)
                           {
                               Transaction tx(db, access);
                               auto result = List(db);
                               if (list)
                               {
                                   return result;
                               }
                               const bool create = action == "create";
                               if (!create && !std::ranges::any_of(result.at("devices"),
                                                                   [&](const Json& row)
                                                                   {
                                                                       return row.at("id") == request.id;
                                                                   }))
                               {
                                   throw Error(3, "DEVICE_NOT_FOUND", "找不到该档案中的设备");
                               }
                               std::string id = create ? NewId() : request.id;
                               if (action == "select")
                               {
                                   if (result.at("current_id") != request.from)
                                   {
                                       throw Error(7, "DEVICE_CHANGED", "当前设备已变化，请重新核对");
                                   }
                                   const bool changed = id != request.from;
                                   if (changed && !request.preview)
                                   {
                                       result = Select(db, tx, id);
                                   }
                                   result["dry_run"] = request.preview;
                                   result["changes_device"] = changed;
                                   result["revokes_access"] = changed;
                               }
                               else
                               {
                                   const auto name = Name(db, request);
                                   auto edit = db.Prepare(create ? "INSERT INTO devices(name,id) VALUES(?,?)"
                                                                 : "UPDATE devices SET name=? WHERE id=?");
                                   edit.Bind(1, name);
                                   edit.Bind(2, id);
                                   edit.Step();
                                   result = List(db);
                                   tx.Commit();
                               }
                               result["id"] = id;
                               return result;
                           });
}
} // namespace atri
