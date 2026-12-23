#include "application/automation_internal.hpp"
#include "application/store.hpp"
#include "core/content.hpp"

namespace atri::automation
{
namespace
{
// 助手的本机写入不能隐式触发所有者的联网策略。嵌套执行只会收窄权限。
thread_local bool delegated = false;
struct CallerScope
{
    bool previous = delegated;
    explicit CallerScope(const Identity& user)
    {
        delegated = delegated || !user.Owner();
    }
    ~CallerScope()
    {
        delegated = previous;
    }
};

// 事务只负责认领，网络和文件操作不持有写锁。中断时宁可保留未知状态，也不重放副作用。
Json Reserve(Database& db, const Identity& user, const Request& request)
{
    const auto key = Digest(request.key);
    Transaction tx(db);
    // 旧回执可能带有路径和安装实例，换机不能返回另一台设备的结果。
    auto device = db.Prepare("SELECT id FROM current_device");
    device.Step();
    const auto hash = Digest(device.Text(0) + "\n" + request.operation + "\n" + request.arguments.dump());
    auto old = db.Prepare("SELECT fingerprint,state,result FROM receipts WHERE actor=? AND key_hash=?");
    old.Bind(1, user.actor);
    old.Bind(2, key);
    if (old.Step())
    {
        if (old.Text(0) != hash)
        {
            throw Error(7, "IDEMPOTENCY_CONFLICT", "同一幂等键已经用于其他参数");
        }
        if (old.Text(1) == "done")
        {
            if (storage::ContainsPrivateData(db, old.Text(2)))
            {
                Deny();
            }
            return Json::parse(old.Text(2));
        }
        if (old.Text(1) == "running")
        {
            throw Error(13, "REQUEST_IN_PROGRESS", "请求正在执行或结果未确认，请核对后再操作", true);
        }
    }
    auto insert = db.Prepare("INSERT INTO receipts(actor,key_hash,fingerprint,state) VALUES(?,?,?,'running') "
                             "ON CONFLICT(actor,key_hash) DO UPDATE SET state='running'");
    insert.Bind(1, user.actor);
    insert.Bind(2, key);
    insert.Bind(3, hash);
    insert.Step();
    tx.Commit();
    return nullptr;
}

void Finish(Database& db, const Identity& user, const Request& request, bool claimed,
            const std::string& outcome, const Json& result = nullptr, const Json& previous = nullptr)
{
    Transaction tx(db);
    if (claimed)
    {
        auto save = db.Prepare("UPDATE receipts SET state=?,result=? WHERE actor=? AND key_hash=?");
        save.Bind(1, outcome == "OK" ? "done" : "failed");
        save.Bind(2, result.dump());
        save.Bind(3, user.actor);
        save.Bind(4, Digest(request.key));
        save.Step();
    }
    Audit(db, user, request, outcome, result, previous);
    tx.Commit();
}
} // namespace

bool Delegated()
{
    return delegated;
}

Json Execute(const Library& library, const Identity& user, const Json& spec, const Request& request,
             const Handler& handler)
{
    CallerScope caller(user);
    const auto& file = library.File();
    const auto& op = request.operation;
    const auto& args = request.arguments;
    storage::CheckLocalDatabase(file);
    if (spec.at("operation") != op || !args.is_object())
    {
        throw Error(2, "INVALID_ARGUMENT", "请求与操作不匹配");
    }
    // 故障恢复绝不能为写入审计或幂等回执而重开甚至改动受损的原库。
    if (op.starts_with("database."))
    {
        if (!user.Owner() || !request.task.empty())
        {
            Deny();
        }
        if (!request.key.empty())
        {
            throw Error(2, "INVALID_ARGUMENT", "数据库维护不保存幂等回执");
        }
        return handler(args);
    }
    const bool read = spec.at("read_only");
    const bool dry = args.value("dry_run", false) || (op == "metadata.order" && !args.value("yes", false));
    const bool record = !read && (!dry || !user.Owner());
    const bool keyed = !request.key.empty() && !read && !dry;
    bool claimed = false;
    Json previous;
    Json result;
    try
    {
        if (!user.Allows(spec))
        {
            Deny();
        }
        if (keyed && (op.starts_with("privacy.") || op.starts_with("agent.") || op.starts_with("remote.") ||
                      op.starts_with("task.") || op.starts_with("bangumi.") || op.starts_with("device.") ||
                      op == "sync.batch" || op == "sync.retry"))
        {
            throw Error(2, "INVALID_ARGUMENT", "该操作不保存幂等回执，请对单项业务请求使用幂等键");
        }
        CheckScope(library, user, request);
        if (op == "agent.audit")
        {
            if (!std::filesystem::exists(file))
            {
                return Json::array();
            }
            auto db = storage::OpenLibrary(file, Access::Read);
            return History(db, user);
        }
        if (keyed)
        {
            auto db = storage::OpenLibrary(
                file, (op == "game.add" || op == "collection.create") ? Access::Create : Access::Write);
            auto cached = Reserve(db, user, request);
            if (!cached.is_null())
            {
                return cached;
            }
            claimed = true;
        }
        if (!dry && spec.at("undo") && std::filesystem::exists(file))
        {
            auto db = storage::OpenLibrary(file, Access::Read);
            Transaction tx(db, Access::Read);
            previous = Previous(db, request);
        }
        if (op == "agent.undo")
        {
            if (!args.value("yes", false))
            {
                throw Error(6, "CONFIRMATION_REQUIRED", "请核对审计记录并确认撤销");
            }
            auto db = storage::OpenLibrary(file, Access::Write);
            result = Undo(db, args.at("id"));
        }
        else if (!user.Owner() && spec.at("permission") == "approval")
        {
            result = Approved(library, user, request, handler);
        }
        else
        {
            result = handler(args);
        }
        Filter(user, op, result);
    }
    catch (const Error& error)
    {
        if ((record || error.exit_code == 5) && std::filesystem::exists(file))
        {
            auto db = storage::OpenLibrary(file, Access::Write);
            Finish(db, user, request, claimed, error.code);
        }
        throw;
    }
    if (record && std::filesystem::exists(file))
    {
        auto db = storage::OpenLibrary(file, Access::Write);
        const bool partial = result.is_object() && result.contains("failed") && result.at("failed") != 0;
        Finish(db, user, request, claimed, partial ? "BATCH_FAILED" : "OK", result, previous);
    }
    return result;
}
} // namespace atri::automation
