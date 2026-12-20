#include "application/tasks.hpp"
#include "application/save_internal.hpp"

#include <algorithm>

namespace atri::automation
{
namespace
{
struct Job
{
    std::string id, actor, state, created;
    Json requests, results;
};

Job LoadJob(Database& db, const Identity& user, const std::string& id)
{
    auto row = db.Prepare("SELECT actor,state,created_at,requests,results FROM tasks WHERE id=?");
    row.Bind(1, id);
    if (!row.Step() || (!user.Owner() && row.Text(0) != user.actor))
    {
        throw Error(3, "TASK_NOT_FOUND", "找不到该任务");
    }
    return Job(id, row.Text(0), row.Text(1), row.Text(2), Json::parse(row.Text(3)), Json::parse(row.Text(4)));
}

Json Describe(const Job& job, bool details)
{
    Json result;
    result["id"] = job.id;
    result["state"] = job.state;
    result["created_at"] = job.created;
    result["total"] = job.requests.size();
    int done = 0, failed = 0;
    for (const auto& entry : job.results)
    {
        if (!entry.is_null())
        {
            ++done;
            if (!entry.at("ok"))
            {
                ++failed;
            }
        }
    }
    result["completed"] = done;
    result["failed"] = failed;
    if (details)
    {
        result["results"] = job.results;
    }
    return result;
}

void Save(Database& db, const Job& job)
{
    auto change = db.Prepare("UPDATE tasks SET state=?,results=? WHERE id=?");
    change.Bind(1, job.state);
    change.Bind(2, job.results.dump());
    change.Bind(3, job.id);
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
    {
        Transaction tx(db);
        auto existing = db.Prepare("SELECT id FROM tasks WHERE submission=?");
        existing.Bind(1, submission);
        if (existing.Step())
        {
            const auto old = LoadJob(db, user, existing.Text(0));
            if (old.requests != requests)
            {
                throw Error(7, "IDEMPOTENCY_CONFLICT", "幂等键已用于其他任务");
            }
            return Describe(old, false);
        }
        auto add = db.Prepare("INSERT INTO tasks(id,actor,source,state,requests,submission) "
                              "VALUES(?,?,?,'queued',?,?)");
        add.Bind(1, id);
        add.Bind(2, user.actor);
        add.Bind(3, user.source);
        add.Bind(4, requests.dump());
        add.Bind(5, submission);
        add.Step();
        tx.Commit();
    }
    Launch(db, id, start);
    return Describe(LoadJob(db, user, id), false);
}

Json Task(const Library& library, const Identity& user, const std::string& operation, const std::string& id,
          const StartTask& start)
{
    const bool read = operation == "task.get" || operation == "task.list";
    if (operation == "task.list" && !std::filesystem::exists(library.File()))
    {
        return Json::array();
    }
    auto db = storage::OpenLibrary(library.File(), read ? Access::Read : Access::Write);
    if (operation == "task.list")
    {
        auto rows = Json::array();
        auto query = db.Prepare("SELECT id FROM tasks WHERE actor=?1 OR ?1='owner' ORDER BY rowid DESC");
        query.Bind(1, user.actor);
        while (query.Step())
        {
            rows.push_back(Describe(LoadJob(db, user, query.Text(0)), false));
        }
        return rows;
    }
    if (read)
    {
        return Describe(LoadJob(db, user, id), true);
    }
    Transaction tx(db);
    auto job = LoadJob(db, user, id);
    const bool active = job.state == "queued" || job.state == "running";
    if (operation == "task.pause" && active)
    {
        job.state = "paused";
    }
    else if (operation == "task.cancel" && (active || job.state == "paused"))
    {
        job.state = "cancelled";
    }
    else if (job.actor == user.actor && operation == "task.resume" && (job.state == "paused" || active))
    {
        // 异常退出可能留下 running。工作进程的档案锁防止两个实例同时处理同一项。
        job.state = "queued";
    }
    else if (job.actor == user.actor && operation == "task.retry" && job.state == "failed")
    {
        for (auto& result : job.results)
        {
            if (!result.is_null() && !result.at("ok"))
            {
                result = nullptr;
            }
        }
        job.state = "queued";
    }
    else
    {
        throw Error(7, "TASK_STATE_CONFLICT", "任务状态或执行身份不允许此次变更");
    }
    Save(db, job);
    tx.Commit();
    if (job.state == "queued")
    {
        Launch(db, id, start);
    }
    return Describe(job, false);
}

void Work(const Library& library, const Identity& user, const std::string& id, const Handler& execute)
{
    auto db = storage::OpenLibrary(library.File(), Access::Write);
    save::ScopeLock lock(library.File(), "task/" + id);
    std::size_t index = 0;
    for (;;)
    {
        Json input;
        {
            Transaction tx(db);
            auto job = LoadJob(db, user, id);
            if (job.actor != user.actor || (job.state != "queued" && job.state != "running"))
            {
                return;
            }
            while (index < job.results.size() && !job.results[index].is_null())
            {
                ++index;
            }
            if (index == job.requests.size())
            {
                job.state = Describe(job, false).at("failed") == 0 ? "succeeded" : "failed";
                Save(db, job);
                tx.Commit();
                return;
            }
            if (job.state == "queued")
            {
                job.state = "running";
                Save(db, job);
            }
            input = job.requests.at(index);
            if (!input.contains("idempotency_key"))
            {
                input["idempotency_key"] = id + "/" + std::to_string(index);
            }
            tx.Commit();
        }

        const auto result = execute(input);
        // 只在单项完成后推进检查点，保留执行期间收到的暂停或取消指令。
        Transaction tx(db);
        auto job = LoadJob(db, user, id);
        job.results[index] = result;
        Save(db, job);
        tx.Commit();
        ++index;
    }
}
} // namespace atri::automation
