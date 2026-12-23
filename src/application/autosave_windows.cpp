#include "application/save_internal.hpp"
#include "application/watch.hpp"
#include "platform/process.hpp"

#include <algorithm>
#include <thread>

#define NOMINMAX
#include <windows.h>

namespace atri
{
void ObserveSaves(Database& db, const std::set<std::string>& installations)
{
    // 计时可以合并同版本的多个进程，备份必须保留实际运行的安装实例。
    std::vector<std::pair<std::string, bool>> changes;
    auto rows = db.Prepare("SELECT installation_id, activity='playing' FROM save_rules WHERE installation_id "
                           "IN (SELECT id FROM local_installations)");
    while (rows.Step())
    {
        const auto id = rows.Text(0);
        const bool running = installations.contains(id);
        if (running != (rows.Number(1) != 0))
        {
            changes.emplace_back(id, running);
        }
    }
    for (const auto& [id, running] : changes)
    {
        auto update = db.Prepare(R"sql(
            UPDATE save_rules SET event=event+1,
                activity=CASE WHEN ?1 THEN 'playing' WHEN json_extract(definition,'$.auto_exit')
                              THEN 'pending' ELSE 'idle' END
            WHERE installation_id=?2 AND (activity='playing')<>?1
        )sql");
        update.Bind(1, running);
        update.Bind(2, id);
        update.Step();
    }
}

namespace
{
using namespace save;
using namespace std::chrono_literals;

struct Job
{
    std::int64_t event = 0;
    std::int64_t interval = 0;
    std::int64_t due = 0;
    std::int64_t poll = 0;
    int retries = 0;
    bool pending = false;
    bool hotkey = false;
    bool changes = false;
    Json last;
};

using Jobs = std::map<std::string, Job>;

void Refresh(Database& db, Jobs& jobs, std::int64_t now)
{
    auto rows = db.Prepare(R"sql(
        SELECT installation_id,event,activity,json_extract(definition,'$.interval_minutes'),
               json_extract(definition,'$.on_change'),json_extract(definition,'$.hotkey')
          FROM save_rules WHERE activity<>'idle' AND installation_id IN (SELECT id FROM local_installations)
    )sql");
    Jobs current;
    while (rows.Step())
    {
        const auto id = rows.Text(0);
        auto& job = current[id];
        if (auto it = jobs.find(id); it != jobs.end() && it->second.event == rows.Number(1))
        {
            job = std::move(it->second);
            continue;
        }
        job.event = rows.Number(1);
        job.pending = rows.Text(2) == "pending";
        job.interval = rows.Number(3) * 60000;
        job.changes = rows.Number(4) != 0;
        job.hotkey = !job.pending && rows.Number(5);
        job.due = now + (job.pending ? 1000 : job.interval);
    }
    jobs.swap(current);
}

void Report(Database& db, const std::string& id, const Job& job, const std::string& status)
{
    auto update = db.Prepare(R"sql(
        UPDATE save_rules SET last_result=?1,
               activity=CASE WHEN activity='pending' THEN 'idle' ELSE activity END
         WHERE installation_id=?2 AND event=?3 AND (last_result<>?1 OR activity='pending')
    )sql");
    update.Bind(1, status);
    update.Bind(2, id);
    update.Bind(3, job.event);
    update.Step();
}

class Shortcut
{
  public:
    ~Shortcut()
    {
        if (registered_)
        {
            UnregisterHotKey(nullptr, 1);
        }
    }
    bool Pressed(Database& db, const Jobs& jobs)
    {
        const bool enabled = std::ranges::any_of(jobs,
                                                 [](const auto& item)
                                                 {
                                                     return item.second.hotkey;
                                                 });
        if (!enabled && registered_)
        {
            UnregisterHotKey(nullptr, 1);
            registered_ = false;
        }
        if (enabled && !registered_ && GetTickCount64() >= retry_)
        {
            registered_ = RegisterHotKey(nullptr, 1, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F8) != 0;
            if (!registered_)
            {
                retry_ = GetTickCount64() + 5000;
                for (const auto& [id, job] : jobs)
                {
                    if (job.hotkey)
                    {
                        Report(db, id, job, "HOTKEY_BUSY");
                    }
                }
            }
        }
        auto message = MSG();
        bool pressed = false;
        while (PeekMessageW(&message, nullptr, WM_HOTKEY, WM_HOTKEY, PM_REMOVE))
        {
            pressed |= message.wParam == 1;
        }
        return registered_ && pressed;
    }

  private:
    bool registered_ = false;
    ULONGLONG retry_ = 0;
};

void Run(Database& db, const fs::path& file, const std::string& id, Job& job, bool pressed, std::int64_t now)
{
    bool due = (job.pending || job.interval || job.retries) && now >= job.due;
    if (!job.pending && job.changes && now >= job.poll)
    {
        job.poll = now + 2000;
        auto state = Apply(file, Access::Read,
                           [&](Database& reader)
                           {
                               return Capture(Objects(file), Load(reader, file, id), false, true);
                           });
        if (const auto* error = std::get_if<Error>(&state))
        {
            Report(db, id, job, error->code);
            return;
        }
        auto& stamp = std::get<Json>(state);
        due |= !job.last.is_null() && job.last != stamp;
        job.last = std::move(stamp);
    }
    if (!due && !(pressed && job.hotkey))
    {
        return;
    }
    auto result = Saves(file).Backup(id, "", job.event);
    if (auto* error = std::get_if<Error>(&result))
    {
        if ((error->retryable || error->code == "EMPTY_SAVE" || error->code == "FILE_ACCESS_FAILED") &&
            job.retries < 3)
        {
            job.due = now + (1000 << job.retries);
            ++job.retries;
            return;
        }
        Report(db, id, job, error->code);
    }
    else
    {
        Report(db, id, job, std::get<Json>(result).at("unchanged") ? "unchanged" : "saved");
    }
    job.pending = false;
    job.retries = 0;
    job.due = now + job.interval;
}
} // namespace

void WatchSaves(std::stop_token stop, const std::filesystem::path& file)
{
    while (!stop.stop_requested())
    {
        try
        {
            storage::LocalProcessing local(file);
            auto db = storage::OpenLibrary(file, Access::Write);
            Jobs jobs;
            Shortcut shortcut;
            std::int64_t version = -1;
            while (!stop.stop_requested())
            {
                const auto now = AwakeMilliseconds();
                {
                    auto changed = db.Prepare("PRAGMA data_version");
                    changed.Step();
                    if (!jobs.empty() || changed.Number(0) != version)
                    {
                        Refresh(db, jobs, now);
                        version = changed.Number(0);
                    }
                }
                const bool pressed = shortcut.Pressed(db, jobs);
                for (auto& [id, job] : jobs)
                {
                    if (stop.stop_requested())
                    {
                        return;
                    }
                    Run(db, file, id, job, pressed, now);
                }
                std::this_thread::sleep_for(300ms);
            }
        }
        catch (const Error&)
        {
            // 写锁冲突或磁盘暂时离线时保留 pending，由下一轮从数据库重新取回。
            std::this_thread::sleep_for(1s);
        }
        catch (const std::filesystem::filesystem_error&)
        {
            std::this_thread::sleep_for(1s);
        }
    }
}
} // namespace atri
