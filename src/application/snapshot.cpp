#include "application/save_internal.hpp"
#include "core/formats.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <thread>

namespace atri::save
{
void Guard(Database& db, const std::string& edition)
{
    auto row = db.Prepare("SELECT 1 FROM restore_journal WHERE edition_id=?");
    row.Bind(1, edition);
    if (row.Step())
    {
        throw Error(7, "RECOVERY_REQUIRED", "该版本有未完成的恢复，请先续办或回滚");
    }
}

Json Snapshot(Database& db, const std::string& id)
{
    auto row = db.Prepare(
        "SELECT edition_id,manifest,name,note,locked,revision,"
        "EXISTS(SELECT 1 FROM save_heads WHERE snapshot_id=s.id AND device_id=(SELECT id FROM "
        "current_device)) FROM snapshots s WHERE s.id=? "
        "AND s.edition_id IN (SELECT e.id FROM editions e JOIN accessible_games g ON g.id=e.game_id)");
    row.Bind(1, id);
    if (!row.Step())
    {
        throw Error(3, "SNAPSHOT_NOT_FOUND", "未找到快照");
    }
    auto snapshot = Json::parse(row.Text(1));
    if (snapshot.at("schema_version") != snapshot_schema_version || snapshot.at("id") != id ||
        snapshot.at("edition_id") != row.Text(0) || !snapshot.at("entries").is_object() ||
        !snapshot.at("roots").is_object())
    {
        throw Error(11, "INVALID_SNAPSHOT", "快照清单与本地记录不符");
    }
    snapshot["name"] = row.Text(2);
    snapshot["note"] = row.Text(3);
    snapshot["locked"] = row.Number(4) != 0;
    snapshot["revision"] = row.Number(5);
    snapshot["current"] = row.Number(6) != 0;
    return snapshot;
}

bool CanReadSnapshot(const Scope& scope, const Json& snapshot)
{
    if (snapshot.at("game_id") != scope.game)
    {
        return false;
    }
    const auto edition = snapshot.at("edition_id").get<std::string>();
    return edition == scope.edition ||
           (std::ranges::find(scope.compatible, edition) != scope.compatible.end() &&
            snapshot.at("roots") == Layout(scope));
}

Json Changes(const Json& from, const Json& to)
{
    auto changes = Json::array();
    auto add = [&](const std::string& path, const std::string& action)
    {
        Json item;
        item["path"] = path;
        item["action"] = action;
        changes.push_back(std::move(item));
    };
    for (const auto& [path, value] : from.items())
    {
        if (!to.contains(path))
        {
            add(path, "remove");
        }
        else if (value != to.at(path))
        {
            add(path, "replace");
        }
    }
    for (const auto& [path, value] : to.items())
    {
        if (!from.contains(path))
        {
            add(path, "create");
        }
    }
    return changes;
}

std::string CurrentSnapshot(Database& db, const std::string& edition)
{
    auto row = db.Prepare("SELECT snapshot_id FROM save_heads WHERE edition_id=? AND device_id=(SELECT id "
                          "FROM current_device)");
    row.Bind(1, edition);
    return row.Step() ? row.Text(0) : "";
}

void SetHead(Database& db, const std::string& edition, const std::string& id)
{
    auto head =
        db.Prepare("INSERT INTO save_heads(edition_id,snapshot_id,device_id) VALUES(?,?,(SELECT id FROM "
                   "current_device)) "
                   "ON CONFLICT(device_id,edition_id) DO UPDATE SET snapshot_id=excluded.snapshot_id");
    head.Bind(1, edition);
    head.Bind(2, id);
    head.Step();
}

Json ExpiringSnapshots(Database& db, const Scope& scope, const std::string& next)
{
    // 新自动快照占一个名额。预览时尚无新 ID，现有进度也应参与下一次淘汰计算。
    auto rows = db.Prepare(R"sql(
        SELECT id FROM snapshots WHERE edition_id=?1 AND locked=0 AND id<>?2
         AND json_extract(manifest,'$.kind')='automatic'
         AND id NOT IN (SELECT snapshot_id FROM routes WHERE snapshot_id IS NOT NULL)
         AND id NOT IN (SELECT target_id FROM restore_journal)
         AND id NOT IN (SELECT snapshot_id FROM save_heads WHERE device_id<>(SELECT id FROM current_device))
         ORDER BY created_at DESC,rowid DESC LIMIT -1 OFFSET ?3
    )sql");
    rows.Bind(1, scope.edition);
    rows.Bind(2, next);
    rows.Bind(3, scope.definition.at("keep").get<int>() - 1);
    auto ids = Json::array();
    while (rows.Step())
    {
        ids.push_back(rows.Text(0));
    }
    return ids;
}

Json Record(Database& db, const Scope& scope, const Json& files, const std::string& kind,
            const std::string& name)
{
    const auto parent = CurrentSnapshot(db, scope.edition);
    const auto layout = Layout(scope);
    if (!parent.empty())
    {
        auto old = Snapshot(db, parent);
        if (old.at("entries") == files && old.at("roots") == layout)
        {
            old["unchanged"] = true;
            return old;
        }
    }
    const auto id = NewId();
    auto info = db.Prepare(
        "SELECT id,strftime('%Y-%m-%dT%H:%M:%fZ','now'),"
        "(SELECT coalesce(sum(elapsed_ms),0)/1000 FROM sessions WHERE edition_id=? AND state<>'deleted') "
        "FROM current_device LIMIT 1");
    info.Bind(1, scope.edition);
    if (!info.Step())
    {
        throw Error(11, "INVALID_DATABASE", "缺少设备信息");
    }
    Json manifest;
    manifest["schema_version"] = snapshot_schema_version;
    manifest["id"] = id;
    manifest["edition_id"] = scope.edition;
    manifest["game_id"] = scope.game;
    manifest["device_id"] = info.Text(0);
    manifest["created_at"] = info.Text(1);
    auto seconds = info.Number(2);
    auto imported = storage::SteamTimes(db, scope.game);
    while (imported.Step())
    {
        if (imported.Text(1) == scope.edition)
        {
            seconds += imported.Number(2);
        }
    }
    manifest["seconds"] = seconds;
    manifest["parent_id"] = parent;
    manifest["kind"] = kind;
    manifest["rule_revision"] = scope.revision;
    manifest["roots"] = layout;
    manifest["entries"] = files;
    std::uint64_t total = 0;
    for (const auto& [path, entry] : files.items())
    {
        total += entry.at("size").get<std::uint64_t>();
    }
    manifest["size"] = total;
    auto insert = db.Prepare("INSERT INTO snapshots(id,edition_id,manifest,name) VALUES(?,?,?,?)");
    insert.Bind(1, id);
    insert.Bind(2, scope.edition);
    insert.Bind(3, manifest.dump());
    insert.Bind(4, name);
    insert.Step();
    SetHead(db, scope.edition, id);
    // 只淘汰本范围内未锁定的自动快照。内容对象仍可能由其他版本和恢复点共享。
    if (kind == "automatic")
    {
        const auto expired = ExpiringSnapshots(db, scope, id);
        if (!expired.empty())
        {
            auto trim = db.Prepare(
                "DELETE FROM snapshots WHERE edition_id=? AND id IN (SELECT value FROM json_each(?))");
            trim.Bind(1, scope.edition);
            trim.Bind(2, expired.dump());
            trim.Step();
        }
    }
    auto result = Snapshot(db, id);
    result["unchanged"] = false;
    return result;
}
} // namespace atri::save

namespace atri
{
using namespace save;

Result<Saves::Json> Saves::Backup(const std::string& installation, const std::string& name,
                                  std::int64_t automaticEvent) const
{
    return Apply(file_, Access::Write,
                 [&](Database& db)
                 {
                     const auto scope = Load(db, file_, installation);
                     ScopeLock lock(file_, scope.edition);
                     Guard(db, scope.edition);
                     const bool automatic = automaticEvent != 0;
                     auto checkEvent = [&]()
                     {
                         if (automatic)
                         {
                             auto match = db.Prepare("SELECT 1 FROM save_rules WHERE installation_id=? "
                                                     "AND event=? AND activity<>'idle'");
                             match.Bind(1, installation);
                             match.Bind(2, automaticEvent);
                             if (!match.Step())
                             {
                                 throw Error(7, "EVENT_CHANGED", "运行状态或规则已变化，放弃过期备份");
                             }
                         }
                     };
                     checkEvent();
                     const Objects objects(file_);
                     auto files = Capture(objects, scope, false);
                     if (files.empty())
                     {
                         throw Error(3, "EMPTY_SAVE", "未找到存档内容，请核对规则和磁盘状态");
                     }
                     std::this_thread::sleep_for(std::chrono::milliseconds(automatic ? 1000 : 200));
                     if (Capture(objects, scope, true) != files)
                     {
                         throw Error(7, "SAVE_CHANGED", "存档仍在变化，未发布快照", true);
                     }
                     Transaction tx(db);
                     checkEvent();
                     storage::Find(db, scope.game, scope.gameRevision);
                     auto result = Record(db, scope, files, automatic ? "automatic" : "manual", name);
                     if (!result.at("unchanged"))
                     {
                         storage::QueueChange(db, scope.edition, "saves", result.at("id"));
                     }
                     tx.Commit();
                     return result;
                 });
}

Result<Saves::Json> Saves::List(const std::string& installation) const
{
    return Apply(file_, Access::Read,
                 [&](Database& db)
                 {
                     Transaction tx(db, Access::Read);
                     const auto scope = Load(db, file_, installation, false);
                     auto rows = db.Prepare(R"sql(
                         SELECT s.id, (SELECT json_group_array(json_object(
                                  'remote_id',r.id,'remote',r.name,'state',t.state,'checked_at',t.checked_at)
                                  ORDER BY r.name)
                              FROM snapshot_sync t JOIN remotes r ON r.id=t.remote_id
                             WHERE t.snapshot_id=s.id),e.name,
                             EXISTS(SELECT 1 FROM snapshot_removals WHERE id=s.id),
                             (SELECT json_group_array(p.id ORDER BY p.created_at DESC,p.id)
                                FROM screenshots p WHERE p.snapshot_id=s.id AND p.snapshot_id<>''
                                  AND p.game_id=e.game_id AND p.spoiler=0)
                         FROM snapshots s JOIN editions e ON e.id=s.edition_id
                         WHERE s.edition_id=?1 OR s.edition_id IN (SELECT value FROM json_each(?2))
                         ORDER BY s.created_at DESC,s.rowid DESC
                     )sql");
                     rows.Bind(1, scope.edition);
                     rows.Bind(2, Json(scope.compatible).dump());
                     auto result = Json::array();
                     while (rows.Step())
                     {
                         auto item = Snapshot(db, rows.Text(0));
                         if (!CanReadSnapshot(scope, item))
                         {
                             continue;
                         }
                         item["edition_name"] = rows.Text(2);
                         item["remote_deleted"] = rows.Number(3) != 0;
                         item["screenshots"] = Json::parse(rows.Text(4));
                         item["shared"] = item.at("edition_id") != scope.edition;
                         if (item.at("shared"))
                         {
                             item["current"] = false;
                         }
                         item["sync"] = Json::parse(rows.Text(1));
                         item["count"] = item.at("entries").size();
                         item.erase("entries");
                         result.push_back(std::move(item));
                     }
                     tx.Commit();
                     return result;
                 });
}

Result<Saves::Json> Saves::Compare(const std::string& installation, const std::string& from,
                                   const std::string& to) const
{
    return Apply(
        file_, Access::Read,
        [&](Database& db)
        {
            const auto scope = Load(db, file_, installation, from.empty());
            const auto target = Snapshot(db, to);
            const auto source = from.empty() ? Json(nullptr) : Snapshot(db, from);
            if (!CanReadSnapshot(scope, target) || (!from.empty() && !CanReadSnapshot(scope, source)))
            {
                throw Error(7, "INCOMPATIBLE_EDITION", "无法直接比较不同版本的存档");
            }
            const auto files = from.empty() ? Capture(Objects(file_), scope, false) : source.at("entries");
            return Changes(files, target.at("entries"));
        });
}

Result<Saves::Json> Saves::Edit(const std::string& snapshot, std::int64_t revision, const Json& changes) const
{
    return Apply(file_, Access::Write,
                 [&](Database& db)
                 {
                     if (changes.empty() || changes.size() != changes.count("name") + changes.count("note") +
                                                                  changes.count("locked"))
                     {
                         throw Error(2, "INVALID_FIELD", "可修改快照名称、备注和锁定状态");
                     }
                     Transaction tx(db);
                     auto item = Snapshot(db, snapshot);
                     if (item.at("revision") != revision)
                     {
                         throw Error(7, "REVISION_CONFLICT", "快照已变化，请刷新时间线");
                     }
                     const bool newlyLocked = !item.at("locked") && changes.value("locked", false);
                     item.update(changes);
                     auto edit = db.Prepare(
                         "UPDATE snapshots SET name=?,note=?,locked=?,revision=revision+1 WHERE id=?");
                     edit.Bind(1, item.at("name").get<std::string>());
                     edit.Bind(2, item.at("note").get<std::string>());
                     edit.Bind(3, item.at("locked").get<bool>());
                     edit.Bind(4, snapshot);
                     edit.Step();
                     if (newlyLocked)
                     {
                         storage::QueueChange(db, item.at("edition_id"), "saves", snapshot);
                     }
                     auto result = Snapshot(db, snapshot);
                     tx.Commit();
                     return result;
                 });
}

Result<Saves::Json> Saves::Remove(const std::string& snapshot, std::int64_t revision, Removal request) const
{
    const auto access = request.preview ? Access::Read : Access::Write;
    return Apply(
        file_, access,
        [&](Database& db)
        {
            request.Validate();
            Transaction tx(db, access);
            auto impact = Snapshot(db, snapshot);
            if (impact.at("revision") != revision)
            {
                throw Error(7, "REVISION_CONFLICT", "快照已变化，请刷新时间线");
            }
            const auto edition = impact.at("edition_id").get<std::string>();
            auto refs = db.Prepare(R"sql(
                SELECT EXISTS(SELECT 1 FROM routes WHERE snapshot_id=?1),
                       EXISTS(SELECT 1 FROM restore_journal WHERE edition_id=?2 OR previous_id=?1 OR target_id=?1),
                       EXISTS(SELECT 1 FROM snapshot_removals WHERE id=?1),
                       EXISTS(SELECT 1 FROM save_heads WHERE snapshot_id=?1)
            )sql");
            refs.Bind(1, snapshot);
            refs.Bind(2, edition);
            if (!refs.Step())
            {
                throw Error(11, "INVALID_DATABASE", "无法核对快照引用");
            }
            impact["route_linked"] = refs.Number(0) != 0;
            impact["recovery"] = refs.Number(1) != 0;
            impact["can_propagate"] = impact.at("kind") != "rollback" && !refs.Number(2);
            impact["protected"] = impact.at("locked") || refs.Number(3) || refs.Number(0) || refs.Number(1);
            impact["count"] = impact.at("entries").size();
            impact.erase("entries");
            impact.erase("roots");
            impact["dry_run"] = request.preview;
            impact["removed"] = !request.preview;
            impact["propagate"] = request.propagate;
            impact["files_deleted"] = 0;
            if (!request.preview)
            {
                if (impact.at("protected"))
                {
                    throw Error(7, "SNAPSHOT_PROTECTED", "当前进度、锁定、关联路线或恢复中的快照不能移除");
                }
                if (request.propagate && !impact.at("can_propagate"))
                {
                    throw Error(7, "LOCAL_SNAPSHOT_ONLY", "回滚点或远端已删除的受保护副本只能在本机移除");
                }
                // 仅本机移除也需记住 ID，避免下次下载又出现在时间线。保留已接收的删除来源。
                auto mark = db.Prepare(R"sql(
                    INSERT INTO snapshot_removals(id,edition_id,source_remote,parent_id,revision,deleted_by)
                    SELECT id,edition_id,source_remote,json_extract(manifest,'$.parent_id'),revision+1,
                           CASE WHEN ?2 THEN (SELECT id FROM current_device) ELSE '' END
                      FROM snapshots WHERE id=?1 ON CONFLICT(id) DO NOTHING
                )sql");
                mark.Bind(1, snapshot);
                mark.Bind(2, request.propagate);
                mark.Step();
                auto remove = db.Prepare("DELETE FROM snapshots WHERE id=?");
                remove.Bind(1, snapshot);
                remove.Step();
                if (request.propagate)
                {
                    storage::QueueChange(db, edition, "saves", snapshot);
                }
            }
            tx.Commit();
            return impact;
        });
}

Result<Saves::Json> Saves::Export(const std::string& snapshot, const fs::path& directory) const
{
    return Apply(file_, Access::Read,
                 [&](Database& db)
                 {
                     auto item = Snapshot(db, snapshot);
                     const auto target = fs::absolute(directory);
                     CheckPath(target);
                     if (directory.empty() || fs::exists(target))
                     {
                         throw Error(7, "OUTPUT_EXISTS", "请指定尚不存在的导出目录");
                     }
                     const auto staging = Below(target.parent_path(), NewId() + ".partial");
                     const Objects objects(file_);
                     for (const auto& [name, entry] : item.at("entries").items())
                     {
                         const auto output = Below(staging, name);
                         fs::create_directories(output.parent_path());
                         fs::copy_file(objects.Verify(entry), output);
                         if (entry.at("digest") != HashFile(output).digest)
                         {
                             throw Error(11, "EXPORT_VERIFY_FAILED", "导出文件校验失败");
                         }
                     }
                     fs::create_directories(staging);
                     std::ofstream manifest(Below(staging, "manifest.json"), std::ios::binary);
                     manifest << item.dump(2);
                     manifest.close();
                     if (!manifest)
                     {
                         throw Error(9, "WRITE_FAILED", "无法完成导出");
                     }
                     PublishNew(staging, target);
                     item["directory"] = Utf8(target);
                     return item;
                 });
}
} // namespace atri
