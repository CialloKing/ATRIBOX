#include "application/save_internal.hpp"
#include "application/sessions.hpp"
#include "platform/process.hpp"
#include "platform/registry.hpp"

#include <algorithm>
#include <fstream>
#include <memory>
#include <set>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace atri::save
{
void CheckStopped(Database& db, const Scope& scope)
{
#ifdef _WIN32
    // 启动器退出到实际进程出现之间可能看不到任何窗口或进程，此时仍不能写入存档。
    auto editions = scope.compatible;
    editions.push_back(scope.edition);
    auto state = db.Prepare(R"sql(
        SELECT EXISTS(SELECT 1 FROM local_installations WHERE edition_id IN (SELECT value FROM json_each(?1))
                      AND unixepoch()-launch_requested BETWEEN 0 AND 59),
               EXISTS(SELECT 1 FROM sessions WHERE edition_id IN (SELECT value FROM json_each(?1))
                      AND device_id=(SELECT id FROM current_device) AND state='running')
    )sql");
    state.Bind(1, Json(editions).dump());
    if (!state.Step())
    {
        throw Error(5, "PROCESS_UNVERIFIED", "无法确认本机会话和启动状态");
    }
    if (state.Number(0))
    {
        throw Error(10, "GAME_STARTING", "请等待启动交接完成后再恢复存档");
    }
    if (state.Number(1))
    {
        throw Error(10, "GAME_RUNNING", "请等待本机会话结束后再恢复存档");
    }
    Targets targets;
    for (const auto& item : storage::ReadPrograms(db))
    {
        if (std::ranges::find(editions, item.edition_id) != editions.end())
        {
            targets.push_back(item);
        }
    }
    targets.emplace_back(scope.game, scope.edition, scope.installation, Utf8(scope.executable));
    const auto running = RunningPrograms(targets, true);
    if (const auto* error = std::get_if<Error>(&running))
    {
        throw *error;
    }
    if (!std::get<ProcessGroups>(running).empty())
    {
        throw Error(10, "GAME_RUNNING", "请先关闭游戏和启动器，稍后再恢复");
    }
#else
    (void)db;
    (void)scope;
    throw Error(5, "PROCESS_UNVERIFIED", "当前系统无法确认游戏已关闭，已禁止覆盖");
#endif
}

Json RestoreReview(const Scope& scope, const std::string& head, const Json& current, const Json& desired,
                   const std::string& recovery)
{
    Json result = Describe(scope);
    result["head_id"] = head;
    result["snapshot_id"] = desired.at("id");
    result["source_edition_id"] = desired.at("edition_id");
    result["shared"] = desired.at("edition_id") != scope.edition;
    result["recovery"] = recovery;
    result["changes"] = Changes(current, desired.at("entries"));
    result["plan"] = Digest(result.dump() + current.dump() + desired.dump());
    return result;
}

namespace
{
struct Destination
{
    const Root& root;
    fs::path path;
};

Destination Resolve(const Scope& scope, const std::string& name)
{
    const auto split = name.find('/');
    const auto root = std::ranges::find(scope.roots, name.substr(0, split), &Root::id);
    if (root == scope.roots.end() || split == std::string::npos)
    {
        throw Error(11, "UNSAFE_PATH", "清单包含未确认的存档根");
    }
    const auto relative = name.substr(split + 1);
    if (root->kind == "directory")
    {
        auto path = Below(root->location, relative);
        if (Excluded(*root, relative))
        {
            throw Error(11, "UNSAFE_PATH", "清单包含已排除的位置");
        }
        return Destination(*root, path);
    }
    if ((root->kind == "file" && relative != "file") ||
        (root->kind == "registry" && relative != "registry.cbor"))
    {
        throw Error(11, "UNSAFE_PATH", "存档选择器与清单不符");
    }
    if (root->kind == "file")
    {
        CheckPath(root->location);
    }
    return Destination(*root, root->location);
}

Json Entry(const Json& files, const std::string& path)
{
    return files.contains(path) ? files.at(path) : Json(nullptr);
}

#ifdef _WIN32
std::string RegistryBytes(const Objects& objects, const Json& entry)
{
    if (entry.is_null())
    {
        return "";
    }
    if (entry.at("size") > 64 * 1024 * 1024)
    {
        throw Error(11, "INVALID_REGISTRY", "注册表对象过大");
    }
    const auto path = objects.Verify(entry);
    std::ifstream input(path, std::ios::binary);
    std::string bytes(entry.at("size").get<std::size_t>(), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) ||
        entry.at("digest") != Digest(bytes))
    {
        throw Error(11, "DAMAGED_OBJECT", "无法读取注册表对象");
    }
    return bytes;
}
#endif

void CheckSnapshot(const Scope& scope, const Objects& objects, const Json& snapshot)
{
    if (!CanReadSnapshot(scope, snapshot) || snapshot.at("roots") != Layout(scope))
    {
        throw Error(7, "INCOMPATIBLE_EDITION", "快照版本或存档根与本机规则不匹配");
    }
    std::set<std::string> seen;
    for (const auto& [name, entry] : snapshot.at("entries").items())
    {
        const auto target = Resolve(scope, name);
        if (!seen.insert(storage::PathKey(target.path)).second)
        {
            throw Error(11, "UNSAFE_PATH", "清单含大小写冲突的路径");
        }
#ifdef _WIN32
        if (target.root.kind == "registry")
        {
            CheckRegistry(RegistryBytes(objects, entry));
            continue;
        }
#endif
        objects.Verify(entry);
    }
}

void Budget(const fs::path& file, const Scope& scope, const Json& current, const Json& target)
{
    std::map<fs::path, std::uintmax_t> required;
    auto reserve = [&](fs::path path, std::uintmax_t bytes)
    {
        while (!fs::exists(path) && path != path.parent_path())
        {
            path = path.parent_path();
        }
        // 以卷为单位同时为回滚副本和替换暂存留出空间。
        auto& total = required[path.root_path()];
        const auto space = fs::space(path).available;
        if (bytes > space || total > space - bytes)
        {
            throw Error(9, "INSUFFICIENT_SPACE", "可用空间不足以同时保存回滚点和待恢复内容");
        }
        total += bytes;
    };
    for (const auto& [name, entry] : current.items())
    {
        reserve(file.parent_path(), entry.at("size"));
    }
    for (const auto& [name, entry] : target.items())
    {
        const auto destination = Resolve(scope, name);
        const auto directory =
            destination.root.kind == "registry" ? file.parent_path() : destination.path.parent_path();
        reserve(directory, entry.at("size"));
    }
}

void Unchanged(const Objects& objects, const Destination& destination, const Json& expected)
{
    if (destination.root.kind == "registry")
    {
#ifdef _WIN32
        if (ReadRegistry(destination.path) == RegistryBytes(objects, expected))
        {
            return;
        }
#endif
    }
    else
    {
        CheckPath(destination.path);
        if (!fs::exists(destination.path)
                ? expected.is_null()
                : fs::is_regular_file(destination.path) && objects.Put(destination.path, false) == expected)
        {
            return;
        }
    }
    throw Error(7, "SAVE_CHANGED", "存档在预览或恢复后发生变化，请先核对本机内容");
}

void WriteOne(Database& db, const Objects& objects, const Destination& destination, const Json& before,
              const Json& after, const std::string& temp, const Scope& scope)
{
    Unchanged(objects, destination, before);
    const auto& path = destination.path;
#ifdef _WIN32
    // 部分标准库会在删除前自动清除只读属性，不能替用户解除保护。
    if (!before.is_null() && destination.root.kind != "registry" &&
        (GetFileAttributesW(path.c_str()) & FILE_ATTRIBUTE_READONLY) != 0)
    {
        throw Error(5, "SAVE_READ_ONLY", "存档包含只读文件，取消替换");
    }
#endif
    if (destination.root.kind == "registry")
    {
#ifdef _WIN32
        RestoreRegistry(path, RegistryBytes(objects, before), RegistryBytes(objects, after));
#endif
    }
    else if (after.is_null())
    {
        fs::remove(path);
    }
    else
    {
        fs::create_directories(path.parent_path());
        const auto staged = Below(path.parent_path(), temp);
        bool copied = false;
        try
        {
            copied = fs::copy_file(objects.Verify(after), staged);
            if (!copied || objects.Put(staged, false) != after)
            {
                throw Error(11, "RESTORE_VERIFY_FAILED", "同卷暂存文件校验失败");
            }
            CheckStopped(db, scope);
            Unchanged(objects, destination, before);
            fs::rename(staged, path);
        }
        catch (...)
        {
            if (copied)
            {
                std::error_code ignored;
                fs::remove(staged, ignored);
            }
            throw;
        }
    }
    Unchanged(objects, destination, after);
}

void Log(Database& db, const Scope& scope, const Json& steps)
{
    auto update = db.Prepare("UPDATE restore_journal SET steps=? WHERE edition_id=?");
    update.Bind(1, steps.dump());
    update.Bind(2, scope.edition);
    update.Step();
}

std::string Finish(Database& db, const Scope& scope, const Json& destination)
{
    Transaction tx(db);
    auto id = destination.at("id").get<std::string>();
    if (destination.at("edition_id") != scope.edition)
    {
        // 兼容版本只提供内容。目标版本沿用自己的父快照和同步身份，不能借用来源的当前指针。
        const auto local = Record(db, scope, destination.at("entries"), "manual", "从兼容版本恢复");
        id = local.at("id").get<std::string>();
    }
    else
    {
        SetHead(db, scope.edition, id);
    }
    auto done = db.Prepare("DELETE FROM restore_journal WHERE edition_id=?");
    done.Bind(1, scope.edition);
    done.Step();
    tx.Commit();
    return id;
}

struct Journal
{
    Json previous;
    Json target;
    Json steps = Json::array();
};

Journal ReadJournal(Database& db, const Scope& scope)
{
    auto row = db.Prepare("SELECT installation_id,previous_id,target_id,rule_revision,steps FROM "
                          "restore_journal WHERE edition_id=?");
    row.Bind(1, scope.edition);
    if (!row.Step())
    {
        throw Error(3, "NO_RECOVERY", "没有需要续办或回滚的恢复");
    }
    if (row.Text(0) != scope.installation || row.Number(3) != scope.revision)
    {
        throw Error(7, "RULE_CHANGED", "恢复使用的安装实例或规则已变化");
    }
    return Journal(Snapshot(db, row.Text(1)), Snapshot(db, row.Text(2)), Json::parse(row.Text(4)));
}

void Begin(Database& db, const Scope& scope, Journal& journal, const Json& current)
{
    Transaction tx(db);
    storage::Find(db, scope.game, scope.gameRevision);
    Guard(db, scope.edition);
    journal.previous = Record(db, scope, current, "rollback", "恢复前");
    auto start = db.Prepare(
        "INSERT INTO restore_journal(edition_id,installation_id,previous_id,target_id,rule_revision) "
        "VALUES(?,?,?,?,?)");
    start.Bind(1, scope.edition);
    start.Bind(2, scope.installation);
    start.Bind(3, journal.previous.at("id").get<std::string>());
    start.Bind(4, journal.target.at("id").get<std::string>());
    start.Bind(5, scope.revision);
    start.Step();
    tx.Commit();
}

void CheckProgress(const Journal& journal, const Json& current, const Scope& scope, const Objects& objects,
                   bool store)
{
    // 只允许日志中的前后两种内容。恢复中断后新写入的第三种进度不能被覆盖。
    const auto& before = journal.previous.at("entries");
    const auto& after = journal.target.at("entries");
    for (const auto& change : Changes(before, current))
    {
        const auto name = change.at("path").get<std::string>();
        if (Entry(current, name) != Entry(after, name))
        {
#ifdef _WIN32
            const auto dst = Resolve(scope, name);
            if (dst.root.kind == "registry" && !journal.steps.empty() &&
                journal.steps.back().at("path") == name && journal.steps.back().at("done") == false)
            {
                const auto bytes = ReadRegistry(dst.path);
                if (RegistryTransition(RegistryBytes(objects, Entry(before, name)), bytes,
                                       RegistryBytes(objects, Entry(after, name))) &&
                    !bytes.empty() && objects.PutBytes(bytes, store) == Entry(current, name))
                {
                    continue;
                }
            }
#else
            (void)scope;
            (void)objects;
            (void)store;
#endif
            throw Error(7, "RECOVERY_CONFLICT", "恢复期间出现其他文件变化，保留现场和恢复前快照");
        }
    }
}

bool PrefixOf(const fs::path& partial, const fs::path& original)
{
    if (!fs::is_regular_file(partial) || fs::file_size(partial) > fs::file_size(original))
    {
        return false;
    }
    std::ifstream a(partial, std::ios::binary), b(original, std::ios::binary);
    std::vector<char> left(65536), right(65536);
    while (a)
    {
        a.read(left.data(), static_cast<std::streamsize>(left.size()));
        const auto count = a.gcount();
        if (!b.read(right.data(), count) || !std::equal(left.begin(), left.begin() + count, right.begin()))
        {
            return false;
        }
    }
    return a.eof() && !a.bad();
}

void CheckStaging(const Journal& journal, const Scope& scope, const Objects& objects, Json& current,
                  bool clean)
{
    // 仅处理日志中未完成的暂存文件，且内容必须仍是已验证对象的前缀。
    for (const auto& step : journal.steps)
    {
        if (step.at("done") == true || step.at("object").is_null())
        {
            continue;
        }
        const auto name = step.at("path").get<std::string>();
        const auto dst = Resolve(scope, name);
        if (dst.root.kind == "registry")
        {
            continue;
        }
        const auto temp = step.at("temporary").get<std::string>();
        RequireComponent(temp);
        if (!temp.starts_with(".atribox-") || !temp.ends_with(".partial"))
        {
            throw Error(11, "INVALID_JOURNAL", "恢复日志中的暂存名无效");
        }
        const auto path = Below(dst.path.parent_path(), temp);
        if (fs::exists(path))
        {
            if (!PrefixOf(path, objects.Verify(step.at("object"))))
            {
                throw Error(7, "RECOVERY_CONFLICT", "恢复暂存内容已被修改，停止清理");
            }
            current.erase(name.substr(0, name.rfind('/') + 1) + temp);
            if (clean)
            {
                fs::remove(path);
            }
        }
    }
}

std::string ApplyFiles(Database& db, const Objects& objects, const Scope& scope, Journal& journal,
                       const Json& current, bool rollback)
{
    const auto& destination = rollback ? journal.previous : journal.target;
    const auto& files = destination.at("entries");
    auto diff = Changes(current, files);
    if (rollback)
    {
        std::reverse(diff.begin(), diff.end());
    }
    for (auto& change : diff)
    {
        CheckStopped(db, scope);
        const auto name = change.at("path").get<std::string>();
        const auto path = Resolve(scope, name);
        const auto temp = ".atribox-" + NewId() + ".partial";
        change["temporary"] = temp;
        change["object"] = Entry(files, name);
        change["done"] = false;
        journal.steps.push_back(change);
        Log(db, scope, journal.steps);
        WriteOne(db, objects, path, Entry(current, name), Entry(files, name), temp, scope);
        journal.steps.back()["done"] = true;
        Log(db, scope, journal.steps);
    }
    if (Capture(objects, scope, false) != files)
    {
        throw Error(11, "RESTORE_VERIFY_FAILED", "恢复后存档与清单不一致");
    }
    return Finish(db, scope, destination);
}
} // namespace
} // namespace atri::save

namespace atri
{
using namespace save;

Result<Saves::Json> Saves::Restore(const RestoreRequest& request) const
{
    const bool recovering = !request.recovery.empty();
    const bool rollback = request.recovery == "rollback";
    if (recovering && !rollback && request.recovery != "resume")
    {
        return Error(2, "INVALID_RECOVERY", "请选择续办或回滚");
    }
    if (!request.preview && (!request.confirmed || request.plan.empty()))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先预览，再确认相同的恢复计划");
    }
    return Apply(file_, request.preview ? Access::Read : Access::Write,
                 [&](Database& db)
                 {
                     const auto scope = Load(db, file_, request.installation);
                     ScopeLock lock(file_, scope.edition);
                     // 一个游戏的兼容版本可能写入同一物理目录，检查进程后也要阻止它们启动。
                     std::vector<std::unique_ptr<ScopeLock>> related;
                     for (const auto& edition : scope.compatible)
                     {
                         related.push_back(std::make_unique<ScopeLock>(file_, edition));
                     }
                     CheckStopped(db, scope);
                     Journal journal;
                     const Objects objects(file_);
                     if (recovering)
                     {
                         journal = ReadJournal(db, scope);
                         CheckSnapshot(scope, objects, journal.previous);
                     }
                     else
                     {
                         Guard(db, scope.edition);
                         journal.target = Snapshot(db, request.snapshot);
                     }
                     if (!rollback)
                     {
                         CheckSnapshot(scope, objects, journal.target);
                     }
                     const auto& desired = rollback ? journal.previous : journal.target;
                     const auto& files = desired.at("entries");
                     auto current = Capture(objects, scope, false);
                     if (recovering)
                     {
                         CheckStaging(journal, scope, objects, current, false);
                         CheckProgress(journal, current, scope, objects, !request.preview);
                     }
                     Budget(save::fs::canonical(file_), scope, current, files);
                     auto result = RestoreReview(scope, CurrentSnapshot(db, scope.edition), current, desired,
                                                 request.recovery);
                     result["dry_run"] = request.preview;
                     if (request.preview)
                     {
                         return result;
                     }
                     if (!scope.steam.empty() && !request.allowSteam && !recovering)
                     {
                         throw Error(6, "STEAM_BACKUP_ONLY", "Steam 默认仅备份，请核对云存档后显式允许恢复");
                     }
                     if (result.at("plan") != request.plan)
                     {
                         throw Error(7, "PLAN_CHANGED", "存档、规则或目标快照已变化，请重新预览");
                     }
                     if (!recovering)
                     {
                         if (Capture(objects, scope, true) != current)
                         {
                             throw Error(7, "SAVE_CHANGED", "存档仍在变化，请重新预览");
                         }
                         CheckStopped(db, scope);
                         Begin(db, scope, journal, current);
                     }
                     else
                     {
                         CheckStaging(journal, scope, objects, current, true);
                     }
                     result["previous_id"] = journal.previous.at("id");
                     try
                     {
                         result["current_id"] = ApplyFiles(db, objects, scope, journal, current, rollback);
                     }
                     catch (...)
                     {
                         if (!recovering)
                         {
                             try
                             {
                                 CheckStopped(db, scope);
                                 auto partial = Capture(objects, scope, false);
                                 CheckStaging(journal, scope, objects, partial, true);
                                 CheckProgress(journal, partial, scope, objects, true);
                                 ApplyFiles(db, objects, scope, journal, partial, true);
                             }
                             catch (...)
                             {
                                 throw Error(7, "RECOVERY_REQUIRED",
                                             "恢复未完成，已保留回滚点。请检查进程和权限后续办或回滚");
                             }
                             throw Error(9, "RESTORE_ROLLED_BACK", "恢复未完成，已复核并还原之前的存档");
                         }
                         throw;
                     }
                     return result;
                 });
}
} // namespace atri
