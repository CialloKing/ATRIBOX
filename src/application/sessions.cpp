#include "application/sessions.hpp"

#include "application/store.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <limits>
#include <sstream>

namespace atri
{
using namespace storage;
namespace fs = std::filesystem;
Targets storage::ReadPrograms(Database& db, const std::string& installation)
{
    // 指定计时程序后排除原启动器。只使用当前设备登记的完整路径。
    auto rows = db.Prepare(R"sql(
        SELECT e.game_id,i.edition_id,i.id,coalesce(p.executable,i.executable)
          FROM local_installations i JOIN editions e ON e.id=i.edition_id
          JOIN accessible_games g ON g.id=e.game_id
          LEFT JOIN tracked_programs p ON p.installation_id=i.id
         WHERE g.deleted_at IS NULL AND (?1='' OR i.id=?1)
         ORDER BY i.id,p.path_key
    )sql");
    rows.Bind(1, installation);
    Targets targets;
    while (rows.Step())
    {
        targets.emplace_back(rows.Text(0), rows.Text(1), rows.Text(2), rows.Text(3));
    }
    return targets;
}

namespace
{
Sessions ReadSessions(Database& db, const std::string& game, const std::string& id = "")
{
    auto query = db.Prepare(R"sql(
        SELECT s.id,e.game_id,s.edition_id,s.device_id,s.started_at,s.checked_at,s.elapsed_ms/1000,s.state,s.revision,
               CASE WHEN s.device_id=(SELECT id FROM current_device) THEN s.installation_id END
          FROM sessions s JOIN editions e ON e.id=s.edition_id JOIN accessible_games g ON g.id=e.game_id
         WHERE g.deleted_at IS NULL AND (?1='' OR e.game_id=?1)
           AND ((?2='' AND s.state<>'deleted') OR s.id=?2)
         ORDER BY s.started_at DESC,s.id
    )sql");
    query.Bind(1, game);
    query.Bind(2, id);
    Sessions result;
    while (query.Step())
    {
        result.emplace_back(query.Text(0), query.Text(1), query.Text(2), query.Text(3), query.Text(4),
                            query.Text(5), query.Number(6), query.Text(7), query.Number(8), query.Text(9));
    }
    return result;
}

std::string Identities(const std::set<std::string>& processes)
{
    std::string result;
    for (const auto& key : processes)
    {
        result += key + "\n";
    }
    return result;
}

bool Overlap(const std::string& saved, const std::set<std::string>& processes)
{
    std::istringstream keys(saved);
    for (std::string key; std::getline(keys, key);)
    {
        if (processes.contains(key))
        {
            return true;
        }
    }
    return false;
}

struct Observation
{
    std::int64_t tick, utc, previousTick, gap;
};

void Checkpoint(Database& db, ProcessGroups pending, const Observation& sample, bool recovering)
{
    const auto tick = sample.tick;
    auto rows = db.Prepare("SELECT id,edition_id,tick_ms,processes FROM sessions WHERE state='running' "
                           "AND device_id=(SELECT id FROM current_device LIMIT 1)");
    struct Active
    {
        std::string id, edition;
        std::int64_t tick;
        std::string processes;
    };
    std::vector<Active> active;
    while (rows.Step())
    {
        active.emplace_back(rows.Text(0), rows.Text(1), rows.Number(2), rows.Text(3));
    }
    for (const auto& current : active)
    {
        const auto found = pending.find(current.edition);
        const bool continuing =
            found != pending.end() && tick >= current.tick && Overlap(current.processes, found->second);
        // 只在同一进程仍存活时补计后台离线期间的时长，不能凭系统时间猜测退出点。
        const bool interrupted = !continuing && (recovering || tick < current.tick);
        auto save = db.Prepare(R"sql(
            UPDATE sessions SET state=?1,tick_ms=?2,processes=?3,elapsed_ms=elapsed_ms+?4,
                checked_at=CASE WHEN ?1='interrupted' THEN checked_at
                                ELSE strftime('%Y-%m-%dT%H:%M:%fZ',?6/1000.0,'unixepoch') END,
                pauses=CASE WHEN ?7>0 THEN json_insert(pauses,'$[#]',json_array(elapsed_ms+?8,?7))
                            ELSE pauses END
            WHERE id=?5
        )sql");
        save.Bind(1, continuing ? "running" : interrupted ? "interrupted" : "completed");
        save.Bind(2, continuing ? tick : 0);
        save.Bind(3, continuing ? Identities(found->second) : "");
        save.Bind(4, interrupted ? 0 : tick - current.tick);
        save.Bind(5, current.id);
        save.Bind(6, sample.utc);
        save.Bind(7, interrupted || sample.previousTick < current.tick ? 0 : sample.gap);
        save.Bind(8, sample.previousTick - current.tick);
        save.Step();
        if (continuing)
        {
            pending.erase(found);
        }
        else
        {
            QueueChange(db, current.edition, "sessions", current.id, true);
            QueueChange(db, current.edition, "saves", "", true);
        }
    }
    for (const auto& [edition, processes] : pending)
    {
        if (processes.empty())
        {
            continue;
        }
        auto insert = db.Prepare(R"sql(
            INSERT INTO sessions(id,edition_id,device_id,tick_ms,processes,started_at,checked_at)
            SELECT ?1,e.id,(SELECT id FROM current_device LIMIT 1),?3,?4,
                   strftime('%Y-%m-%dT%H:%M:%fZ',?5/1000.0,'unixepoch'),
                   strftime('%Y-%m-%dT%H:%M:%fZ',?5/1000.0,'unixepoch') FROM editions e
              JOIN accessible_games g ON g.id=e.game_id WHERE e.id=?2 AND g.deleted_at IS NULL
        )sql");
        insert.Bind(1, NewId());
        insert.Bind(2, edition);
        insert.Bind(3, tick);
        insert.Bind(4, Identities(processes));
        insert.Bind(5, sample.utc);
        insert.Step();
        // 从 Steam 或资源管理器进入的作品也在首次观察到实际进程时更新。
        MarkPlaying(db, edition);
    }
}
} // namespace

Playtime::Playtime(fs::path database) : file_(std::move(database))
{
}

Result<Targets> Playtime::Programs() const
{
    return Invoke(file_, Access::Read,
                  [](Database& db)
                  {
                      return ReadPrograms(db);
                  });
}

Result<Targets> Playtime::SetPrograms(const std::string& game, const std::string& installation,
                                      const std::vector<fs::path>& programs, std::int64_t revision) const
{
    return Invoke(
        file_, Access::Write,
        [&](Database& db)
        {
            std::map<std::string, std::string> paths;
            for (const auto& file : programs)
            {
                if (!fs::is_regular_file(file))
                {
                    throw Error(3, "EXECUTABLE_NOT_FOUND", "计时程序不存在");
                }
                const auto absolute = fs::canonical(file);
                paths[PathKey(absolute)] = Utf8(absolute);
            }
            Transaction transaction(db);
            const auto current = Find(db, game, revision);
            const auto targets = ReadPrograms(db, RequireText(installation));
            if (targets.empty() || targets.front().game_id != current.id)
            {
                throw Error(3, "INSTALLATION_NOT_FOUND", "作品没有该安装实例");
            }
            auto clear = db.Prepare("DELETE FROM tracked_programs WHERE installation_id=?");
            clear.Bind(1, installation);
            clear.Step();
            for (const auto& [key, path] : paths)
            {
                auto conflict = db.Prepare("SELECT 1 FROM local_programs WHERE path_key=?1 UNION ALL "
                                           "SELECT 1 FROM local_installations WHERE path_key=?1 AND id<>?2");
                conflict.Bind(1, key);
                conflict.Bind(2, installation);
                if (conflict.Step())
                {
                    throw Error(7, "TRACKING_CONFLICT", "此程序已关联其他安装实例");
                }
                auto add = db.Prepare(
                    "INSERT INTO tracked_programs(installation_id,executable,path_key) VALUES(?,?,?)");
                add.Bind(1, installation);
                add.Bind(2, path);
                add.Bind(3, key);
                add.Step();
            }
            const auto result = ReadPrograms(db, installation);
            if (targets.size() != result.size() ||
                !std::ranges::equal(targets, result, std::ranges::equal_to(), &TrackTarget::executable,
                                    &TrackTarget::executable))
            {
                Touch(db, current.id);
            }
            transaction.Commit();
            return result;
        });
}

Result<Sessions> Playtime::List(const std::string& game) const
{
    return Invoke(file_, Access::Read,
                  [&](Database& db)
                  {
                      return ReadSessions(db, game);
                  });
}

namespace
{
Result<Session> ChangeSession(const fs::path& file, const std::string& id, std::int64_t revision,
                              std::int64_t seconds, const Removal* remove)
{
    const auto access = remove && remove->preview ? Access::Read : Access::Write;
    return Invoke(file, access,
                  [&](Database& db)
                  {
                      if (remove)
                      {
                          remove->Validate();
                      }
                      if (seconds < 0 || seconds > std::numeric_limits<std::int64_t>::max() / 1000)
                      {
                          throw Error(2, "INVALID_DURATION", "时长必须是有效的非负秒数");
                      }
                      Transaction transaction(db, access);
                      const auto rows = ReadSessions(db, "", RequireText(id));
                      if (rows.empty() || rows.front().state == "deleted")
                      {
                          throw Error(3, "SESSION_NOT_FOUND", "找不到会话");
                      }
                      const auto& current = rows.front();
                      if (current.state == "running")
                      {
                          throw Error(10, "GAME_RUNNING", "请在会话结束后修改时长");
                      }
                      if (current.revision != revision)
                      {
                          throw Error(7, "REVISION_CONFLICT", "会话已变化，请重新读取");
                      }
                      if (remove && remove->preview)
                      {
                          transaction.Commit();
                          return current;
                      }
                      if (remove || current.seconds != seconds)
                      {
                          auto history =
                              db.Prepare("INSERT INTO session_edits(session_id,revision,elapsed_ms,state) "
                                         "SELECT id,revision,elapsed_ms,state FROM sessions WHERE id=?");
                          history.Bind(1, id);
                          history.Step();
                          auto edit = db.Prepare(
                              "UPDATE sessions SET revision=revision+1, "
                              "elapsed_ms=CASE WHEN ?1 THEN elapsed_ms ELSE ?2 END, "
                              "state=CASE WHEN ?1 THEN 'deleted' ELSE state END, "
                              "deleted_by=CASE WHEN ?4 THEN (SELECT id FROM current_device) END WHERE id=?3");
                          edit.Bind(1, remove != nullptr);
                          edit.Bind(2, seconds * 1000);
                          edit.Bind(3, id);
                          edit.Bind(4, remove && remove->propagate);
                          edit.Step();
                          if (!remove || remove->propagate)
                          {
                              QueueChange(db, current.edition_id, "sessions", id);
                          }
                      }
                      auto result = ReadSessions(db, "", id).front();
                      transaction.Commit();
                      return result;
                  });
}
} // namespace

Result<Session> Playtime::Edit(const std::string& id, std::int64_t revision, std::int64_t seconds) const
{
    return ChangeSession(file_, id, revision, seconds, nullptr);
}

Result<Session> Playtime::Remove(const std::string& id, std::int64_t revision, Removal request) const
{
    return ChangeSession(file_, id, revision, 0, &request);
}

Result<bool> Playtime::Sample(const ProcessGroups& groups, std::int64_t awakeMs, bool flush,
                              const ActiveInstallations& active,
                              std::chrono::system_clock::time_point observed)
{
    using namespace std::chrono;
    const auto utc = duration_cast<milliseconds>(observed.time_since_epoch()).count();
    // 普通采样不写库，但要记住休眠前最后一次观察。只由清醒计数器增加时长。
    const auto delta =
        observedTick_ >= 0 && awakeMs >= observedTick_ ? (utc - observedUtc_) - (awakeMs - observedTick_) : 0;
    const Observation sample{awakeMs, utc, observedTick_, !previous_.empty() && delta >= 1000 ? delta : 0};
    if (!flush && !sample.gap && last_ >= 0 && awakeMs >= last_ &&
        (groups.empty() || awakeMs - last_ < 30000) && groups == previous_)
    {
        observedTick_ = awakeMs;
        observedUtc_ = utc;
        return false;
    }
    auto result = Invoke(file_, Access::Write,
                         [&](Database& db)
                         {
                             Transaction transaction(db);
                             Checkpoint(db, groups, sample, last_ < 0);
                             // 会话仍按版本合并，仅保存本机能确定的实例。多实例重叠时清空提示。
                             for (const auto& [edition, installation] : active)
                             {
                                 auto link = db.Prepare(R"sql(
                                     UPDATE sessions SET installation_id=(
                                         SELECT id FROM local_installations WHERE id=?1 AND edition_id=?2)
                                     WHERE edition_id=?2 AND state='running'
                                       AND device_id=(SELECT id FROM current_device LIMIT 1)
                                 )sql");
                                 link.Bind(1, installation);
                                 link.Bind(2, edition);
                                 link.Step();
                             }
                             transaction.Commit();
                             return true;
                         });
    if (std::holds_alternative<bool>(result))
    {
        observedTick_ = awakeMs;
        observedUtc_ = utc;
        previous_ = groups;
        last_ = awakeMs;
    }
    return result;
}
} // namespace atri
