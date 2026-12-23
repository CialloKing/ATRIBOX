#include "application/statistics.hpp"
#include "application/sync_internal.hpp"
#include "sync/transfer.hpp"

namespace atri::sync
{
Json TrackTransfer(Database& db, const Json& target, bool record,
                   const std::function<Json(TransferActivity&)>& action)
{
    TransferActivity activity;
    if (!record)
    {
        return action(activity);
    }
    activity.bytes.measured = target.at("kind") != "git";
    const auto finish = [&](const std::string& error)
    {
        try
        {
            auto insert = db.Prepare(R"sql(
                INSERT INTO transfer_history(remote_id,games,uploaded,downloaded,retries,error)
                VALUES(?1,?2,CASE WHEN ?3 THEN ?4 END,CASE WHEN ?3 THEN ?5 END,?6,?7)
            )sql");
            insert.Bind(1, target.at("id").get<std::string>());
            insert.Bind(2, Json(activity.games).dump());
            insert.Bind(3, activity.bytes.measured);
            insert.Bind(4, activity.bytes.uploaded);
            insert.Bind(5, activity.bytes.downloaded);
            insert.Bind(6, activity.retries);
            insert.Bind(7, error);
            insert.Step();
            return true;
        }
        catch (const Error&)
        {
            // 发布可能已完成。统计写入失败不能触发重复传输或替换原有错误。
            return false;
        }
    };
    try
    {
        auto result = action(activity);
        if (!finish(result.value("failed", 0) ? "PARTIAL_FAILURE" : ""))
        {
            result["traffic_recorded"] = false;
        }
        return result;
    }
    catch (const Error& error)
    {
        finish(error.code);
        throw;
    }
    catch (const Json::exception&)
    {
        finish("INVALID_REPOSITORY");
        throw;
    }
    catch (const std::filesystem::filesystem_error&)
    {
        finish("FILE_ACCESS_FAILED");
        throw;
    }
}
} // namespace atri::sync

namespace atri
{
namespace
{
using Json = nlohmann::json;

struct Flow
{
    std::int64_t operations = 0, failures = 0, retries = 0, unknown = 0;
    std::int64_t uploaded = 0, downloaded = 0;

    void Add(const Statement& row)
    {
        operations += row.Number(2);
        failures += row.Number(3);
        retries += row.Number(4);
        unknown += row.Number(5);
        uploaded += row.Number(6);
        downloaded += row.Number(7);
    }

    Json Report() const
    {
        Json result;
        result["operations"] = operations;
        result["failures"] = failures;
        result["retries"] = retries;
        result["unmeasured"] = unknown;
        result["measured_upload_bytes"] = uploaded;
        result["measured_download_bytes"] = downloaded;
        result["uploaded_bytes"] = unknown ? Json(nullptr) : Json(uploaded);
        result["downloaded_bytes"] = unknown ? Json(nullptr) : Json(downloaded);
        return result;
    }
};

Json ReportFlows(Database* db, const YearFilter& filter, const std::string& remote)
{
    Flow total;
    std::map<std::string, Flow> targets;
    auto days = Json::object();
    if (db)
    {
        // 一次同步可能传输多个作品的清单或共用块。无法安全拆分时整次排除，不能按作品重复计数。
        auto rows = db->Prepare(R"sql(
            WITH excluded(id) AS (
                SELECT id FROM games WHERE hidden=1 OR deleted_at IS NOT NULL
                UNION SELECT value FROM json_each(?5)
            ), blocked(id) AS (
                SELECT id FROM excluded
                UNION SELECT remote_game FROM sync_bindings b JOIN editions e ON e.id=b.edition_id
                    WHERE e.game_id IN excluded
            )
            SELECT r.name,date(h.finished_at+?3,'unixepoch'),count(*),sum(h.error<>''),
                   sum(h.retries),sum(h.uploaded IS NULL),sum(h.uploaded),sum(h.downloaded)
              FROM transfer_history h JOIN remotes r ON r.id=h.remote_id
             WHERE h.finished_at>=unixepoch(?1)-?3 AND h.finished_at<unixepoch(?2)-?3
               AND (?4='' OR r.name=?4)
               AND NOT EXISTS(SELECT 1 FROM json_each(h.games) WHERE value IN blocked)
             GROUP BY r.name,2
        )sql");
        rows.Bind(1, std::to_string(filter.year) + "-01-01");
        rows.Bind(2, std::to_string(filter.year + 1) + "-01-01");
        rows.Bind(3, filter.offsetMinutes * 60);
        rows.Bind(4, remote);
        rows.Bind(5, Json(filter.exclude).dump());
        while (rows.Step())
        {
            Flow day;
            day.Add(rows);
            days[rows.Text(0)][rows.Text(1)] = day.Report();
            targets[rows.Text(0)].Add(rows);
            total.Add(rows);
        }
    }
    auto result = total.Report();
    result["year"] = filter.year;
    result["offset_minutes"] = filter.offsetMinutes;
    auto& groups = result["targets"] = Json::object();
    for (const auto& [target, flow] : targets)
    {
        auto& group = groups[target] = flow.Report();
        group["days"] = std::move(days.at(target));
    }
    return result;
}
} // namespace

Result<Json> TransferReport(const Library& library, const YearFilter& filter, const std::string& remote)
{
    if (filter.year < 1000 || filter.year > 9998 || filter.offsetMinutes < -720 || filter.offsetMinutes > 840)
    {
        return Error(2, "INVALID_PERIOD", "请核对年份和 UTC 偏移分钟数");
    }
    if (!filter.game.empty())
    {
        return Error(2, "INVALID_ARGUMENT", "传输流量只能按目标统计");
    }
    auto result = storage::Invoke(library.File(), Access::Read,
                                  [&](Database& db)
                                  {
                                      return ReportFlows(&db, filter, remote);
                                  });
    if (const auto* error = std::get_if<Error>(&result); error && error->code == "GAME_NOT_FOUND")
    {
        return ReportFlows(nullptr, filter, remote);
    }
    return result;
}
} // namespace atri
