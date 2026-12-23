#include "application/tasks.hpp"
#include "application/save_internal.hpp"

namespace atri::automation
{
namespace
{
Json Describe(Database& db, const Identity& user, const std::string& id, bool details = false)
{
    auto row = db.Prepare("SELECT actor,state,created_at,source,count(*),count(ok),sum(ok=0) "
                          "FROM tasks JOIN task_items ON task_id=id WHERE id=? AND device_id=(SELECT id FROM "
                          "current_device) GROUP BY id");
    row.Bind(1, id);
    if (!row.Step() || (!user.Owner() && row.Text(0) != user.actor))
    {
        throw Error(3, "TASK_NOT_FOUND", "找不到该任务");
    }
    Json result;
    result["id"] = id;
    result["actor"] = row.Text(0);
    result["state"] = row.Text(1);
    result["created_at"] = row.Text(2);
    result["source"] = row.Text(3);
    result["total"] = row.Number(4);
    result["completed"] = row.Number(5);
    result["failed"] = row.Number(6);
    if (details)
    {
        // 投影可能已删去作品 ID，扫描和年度统计也可能只返回汇总值。隐藏后不再展示旧的此类结果。
        auto items = db.Prepare(R"sql(
            SELECT coalesce(result,'null'),request,
                   privacy_generation < coalesce((SELECT generation FROM privacy),0)
                   AND (json_type(request,'$.fields') IS NOT NULL
                        OR json_extract(request,'$.operation') LIKE 'stats.%'
                        OR json_extract(request,'$.operation')='library.scan')
              FROM task_items WHERE task_id=? ORDER BY position
        )sql");
        items.Bind(1, id);
        auto& results = result["results"] = Json::array();
        while (items.Step())
        {
            const auto document = items.Text(0);
            if (items.Number(2) || storage::ContainsPrivateData(db, items.Text(1)) ||
                storage::ContainsPrivateData(db, document))
            {
                Json blocked;
                blocked["ok"] = false;
                blocked["error"]["code"] = "PERMISSION_DENIED";
                blocked["error"]["message"] = "结果已受隐私保护";
                blocked["error"]["retryable"] = false;
                results.push_back(std::move(blocked));
                continue;
            }
            results.push_back(Json::parse(document));
        }
    }
    return result;
}

void State(Database& db, const std::string& id, const std::string& state)
{
    auto change = db.Prepare("UPDATE tasks SET state=? WHERE id=?");
    change.Bind(1, state);
    change.Bind(2, id);
    change.Step();
}

void Launch(Database& db, const std::string& id, const StartTask& start)
{
    try
    {
        start(id);
    }
    catch (const Error&)
    {
        auto mark = db.Prepare("UPDATE tasks SET state='paused' WHERE id=? AND state='queued'");
        mark.Bind(1, id);
        mark.Step();
        throw;
    }
}
} // namespace

Json Submit(const Library& library, const Identity& user, const Json& requests, const std::string& key,
            const StartTask& start)
{
    if (requests.empty() || requests.size() > 10000)
    {
        throw Error(2, "INVALID_BATCH", "异步任务需要 1 至 10000 个请求");
    }
    storage::CheckLocalDatabase(library.File());
    auto db = storage::OpenLibrary(library.File(), Access::Create);
    const auto id = NewId();
    const auto submission = Digest(user.actor + "\n" + (key.empty() ? id : key));
    std::string hashes;
    for (auto input : requests)
    {
        input.erase("request_id");
        hashes += Digest(input.dump());
    }
    const auto fingerprint = Digest(hashes);
    {
        Transaction tx(db);
        auto existing = db.Prepare("SELECT id,fingerprint FROM tasks WHERE submission=?");
        existing.Bind(1, submission);
        if (existing.Step())
        {
            if (existing.Text(1) != fingerprint)
            {
                throw Error(7, "IDEMPOTENCY_CONFLICT", "幂等键已用于其他任务");
            }
            return Describe(db, user, existing.Text(0));
        }
        auto add = db.Prepare("INSERT INTO tasks(id,actor,source,state,fingerprint,submission,device_id) "
                              "VALUES(?,?,?,'queued',?,?,(SELECT id FROM current_device))");
        add.Bind(1, id);
        add.Bind(2, user.actor);
        add.Bind(3, user.source);
        add.Bind(4, fingerprint);
        add.Bind(5, submission);
        add.Step();
        std::int64_t position = 0;
        for (const auto& input : requests)
        {
            auto item = db.Prepare("INSERT INTO task_items(task_id,position,request) VALUES(?,?,?)");
            item.Bind(1, id);
            item.Bind(2, position++);
            item.Bind(3, input.dump());
            item.Step();
        }
        tx.Commit();
    }
    Launch(db, id, start);
    return Describe(db, user, id);
}

Json Task(const Library& library, const Identity& user, const std::string& operation, const std::string& id,
          const StartTask& start)
{
    const bool read = operation == "task.get" || operation == "task.list";
    if (!std::filesystem::exists(library.File()))
    {
        if (operation == "task.list")
        {
            return Json::array();
        }
        throw Error(3, "TASK_NOT_FOUND", "找不到该任务");
    }
    auto db = storage::OpenLibrary(library.File(), read ? Access::Read : Access::Write);
    if (operation == "task.list")
    {
        auto rows = Json::array();
        auto query = db.Prepare("SELECT id FROM tasks WHERE device_id=(SELECT id FROM current_device) AND "
                                "(actor=?1 OR ?1='owner') ORDER BY rowid DESC");
        query.Bind(1, user.actor);
        while (query.Step())
        {
            rows.push_back(Describe(db, user, query.Text(0)));
        }
        return rows;
    }
    if (read)
    {
        return Describe(db, user, id, true);
    }
    Transaction tx(db);
    const auto job = Describe(db, user, id);
    const auto& old = job.at("state");
    const bool active = old == "queued" || old == "running";
    std::string next;
    if (operation == "task.pause" && active)
    {
        next = "paused";
    }
    else if (operation == "task.cancel" && (active || old == "paused"))
    {
        next = "cancelled";
    }
    else if (job.at("actor") == user.actor && operation == "task.resume" && (old == "paused" || active))
    {
        // 异常退出可能留下 running。工作进程的档案锁防止两个实例同时处理同一项。
        next = "queued";
    }
    else if (job.at("actor") == user.actor && operation == "task.retry" && old == "failed")
    {
        auto reset = db.Prepare("UPDATE task_items SET result=NULL WHERE task_id=? AND ok=0");
        reset.Bind(1, id);
        reset.Step();
        next = "queued";
    }
    else
    {
        throw Error(7, "TASK_STATE_CONFLICT", "任务状态或执行身份不允许此次变更");
    }
    State(db, id, next);
    tx.Commit();
    if (next == "queued")
    {
        Launch(db, id, start);
    }
    return Describe(db, user, id);
}

void Work(const Library& library, const Identity& user, const std::string& id, const Handler& execute)
{
    auto db = storage::OpenLibrary(library.File(), Access::Write);
    save::ScopeLock lock(library.File(), "task/" + id);
    for (;;)
    {
        Json input;
        std::int64_t index = 0;
        {
            Transaction tx(db);
            auto job = db.Prepare("SELECT state FROM tasks WHERE id=? AND actor=? AND device_id=(SELECT id "
                                  "FROM current_device)");
            job.Bind(1, id);
            job.Bind(2, user.actor);
            if (!job.Step() || (job.Text(0) != "queued" && job.Text(0) != "running"))
            {
                return;
            }
            auto pending =
                db.Prepare("SELECT position,request FROM task_items WHERE task_id=? AND ok IS NULL "
                           "ORDER BY position LIMIT 1");
            pending.Bind(1, id);
            if (!pending.Step())
            {
                State(db, id, Describe(db, user, id).at("failed") == 0 ? "succeeded" : "failed");
                tx.Commit();
                return;
            }
            if (job.Text(0) == "queued")
            {
                State(db, id, "running");
            }
            index = pending.Number(0);
            input = Json::parse(pending.Text(1));
            // 以开始执行时的可见范围为准，避免执行与结果落库之间发生隐藏。
            auto mark = db.Prepare(
                "UPDATE task_items SET privacy_generation=coalesce((SELECT generation FROM privacy),0) "
                "WHERE task_id=? AND position=?");
            mark.Bind(1, id);
            mark.Bind(2, index);
            mark.Step();
            if (!input.contains("idempotency_key"))
            {
                input["idempotency_key"] = id + "/" + std::to_string(index);
            }
            tx.Commit();
        }

        const auto result = execute(input);
        // 每次仅提交一个检查点，不重写已完成的结果或覆盖执行期间收到的暂停和取消。
        auto checkpoint = db.Prepare("UPDATE task_items SET result=? WHERE task_id=? AND position=?");
        checkpoint.Bind(1, result.dump());
        checkpoint.Bind(2, id);
        checkpoint.Bind(3, index);
        checkpoint.Step();
    }
}
} // namespace atri::automation
