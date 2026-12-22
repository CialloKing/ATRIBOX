#include "application/statistics.hpp"
#include "application/store.hpp"
#include "core/playtime.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <limits>
#include <set>
#include <sstream>

namespace atri
{
namespace
{
using Json = nlohmann::json;
using namespace std::chrono;
using Totals = std::map<std::string, std::int64_t>;

std::string Date(sys_days day)
{
    const year_month_day date(day);
    std::ostringstream out;
    out << int(date.year()) << '-' << std::setfill('0') << std::setw(2) << unsigned(date.month()) << '-'
        << std::setw(2) << unsigned(date.day());
    return out.str();
}

void Add(std::int64_t& total, std::int64_t amount)
{
    if (amount < 0 || amount > std::numeric_limits<std::int64_t>::max() - total)
    {
        throw Error(11, "INVALID_DURATION", "会话或存储统计超出范围");
    }
    total += amount;
}

struct TotalsByGame
{
    Game game;
    std::int64_t seconds = 0;
    int count = 0;
};

struct SessionSpan
{
    using Time = sys_time<milliseconds>;
    Time start, finish;
    std::int64_t seconds, active;
    Json pauses;

    SessionSpan(Statement& row, int offset)
        : start(Time(milliseconds(row.Number(2))) + minutes(offset)), seconds(row.Number(4)),
          active(std::max<std::int64_t>(1, row.Number(3) - row.Number(2)))
    {
        // 仅有起止点的记录按跨度分摊。带暂停位置时，用首次修订还原原始清醒区间。
        if (row.Text(5) == "[]")
        {
            finish = start + milliseconds(active);
            return;
        }
        pauses = Json::parse(row.Text(5), nullptr, false);
        active = row.Number(6);
        if (!ValidPauses(pauses, active))
        {
            throw Error(11, "INVALID_DURATION", "会话暂停区间与原始时长不符");
        }
        active = std::max<std::int64_t>(1, active);
        finish = start + milliseconds(active);
        for (const auto& pause : pauses)
        {
            finish += milliseconds(pause[1].get<std::int64_t>());
        }
    }

    std::int64_t Elapsed(Time point) const
    {
        if (point <= start)
        {
            return 0;
        }
        if (point >= finish)
        {
            return seconds;
        }
        std::int64_t position = (point - start).count();
        for (const auto& pause : pauses)
        {
            const auto at = pause[0].get<std::int64_t>();
            if (position <= at)
            {
                break;
            }
            position = std::max(at, position - pause[1].get<std::int64_t>());
        }
        // 先按原始进度求累计值再作差，跨日和修订后都不会丢失余秒或把时长分给休眠。
        return static_cast<std::int64_t>(static_cast<long double>(seconds) * position / active);
    }
};

struct Annual
{
    Totals daily, weekly, monthly, devices, tags, developers;
    std::int64_t total = 0, longest = 0, logical = 0, unique = 0, pictures = 0;
    int count = 0, completed = 0, best = 0;
    Json ranks = Json::array();

    void Read(Database& db, const YearFilter& filter);
    Json Report(const YearFilter& filter);
};

void Annual::Read(Database& db, const YearFilter& filter)
{
    const sys_days begin(year(filter.year) / January / 1);
    const sys_days end(year(filter.year + 1) / January / 1);
    const std::set<std::string> excluded(filter.exclude.begin(), filter.exclude.end());
    std::map<std::string, TotalsByGame> selected;
    auto games = db.Prepare("SELECT id,title,status FROM games WHERE hidden=0 AND deleted_at IS NULL "
                            "AND (?1='' OR id=?1)");
    games.Bind(1, filter.game);
    while (games.Step())
    {
        const auto id = games.Text(0);
        if (!excluded.contains(id))
        {
            auto& game = selected[id].game;
            game.id = id;
            game.title = games.Text(1);
            game.status = games.Text(2);
        }
    }

    auto sessions = db.Prepare(R"sql(
        SELECT e.game_id,device_id,round(unixepoch(started_at,'subsec')*1000),
               round(unixepoch(checked_at,'subsec')*1000),elapsed_ms/1000,pauses,
               CASE WHEN pauses<>'[]' THEN coalesce(
                   (SELECT elapsed_ms FROM session_edits WHERE session_id=s.id AND revision=1),
                   s.elapsed_ms) END
          FROM sessions s JOIN editions e ON e.id=s.edition_id
         WHERE s.state<>'deleted' AND elapsed_ms>=1000
    )sql");
    while (sessions.Step())
    {
        const auto id = sessions.Text(0);
        if (!selected.contains(id))
        {
            continue;
        }
        const SessionSpan span(sessions, filter.offsetMinutes);
        if (span.start >= end || span.finish <= begin)
        {
            continue;
        }
        const auto amount = span.Elapsed(end) - span.Elapsed(begin);
        if (!amount)
        {
            continue;
        }
        Add(total, amount);
        longest = std::max(longest, amount);
        ++count;
        Add(devices[sessions.Text(1)], amount);
        auto& item = selected.at(id);
        Add(item.seconds, amount);
        ++item.count;
        for (auto day = std::max(begin, floor<days>(span.start)); day < end && day < span.finish;
             day += days(1))
        {
            const auto part = span.Elapsed(day + days(1)) - span.Elapsed(day);
            if (part)
            {
                const auto date = Date(day);
                Add(daily[date], part);
                Add(weekly[Date(day - days(weekday(day).iso_encoding() - 1))], part);
                Add(monthly[date.substr(0, 7)], part);
            }
        }
    }
    const auto order = ReadSourceOrder(db.File());
    for (const auto& [id, item] : selected)
    {
        if (!item.count)
        {
            continue;
        }
        Json row;
        row["game_id"] = id;
        row["title"] = item.game.title;
        row["seconds"] = item.seconds;
        row["sessions"] = item.count;
        row["completed"] = item.game.status == "completed";
        completed += item.game.status == "completed";
        ranks.push_back(std::move(row));
        auto metadata = storage::ReadMetadata(db, item.game, order);
        // clang-format off
        static constexpr const char* labels[] =
        {
            "tags", "developer"
        };
        // clang-format on
        for (auto key : labels)
        {
            std::set<std::string> seen;
            std::istringstream lines(metadata.fields[key].value);
            for (std::string value; std::getline(lines, value);)
            {
                if (!value.empty() && seen.insert(value).second)
                {
                    Add((key == std::string_view("tags") ? tags : developers)[value], item.seconds);
                }
            }
        }
    }
    std::stable_sort(ranks.begin(), ranks.end(),
                     [](const Json& a, const Json& b)
                     {
                         return a.at("seconds") > b.at("seconds");
                     });
    std::set<std::string> digests;
    auto files = db.Prepare(
        "SELECT e.game_id,json_extract(f.value,'$.digest'),json_extract(f.value,'$.size') "
        "FROM snapshots s JOIN editions e ON e.id=s.edition_id, json_each(s.manifest,'$.entries') f");
    while (files.Step())
    {
        if (selected.contains(files.Text(0)))
        {
            Add(logical, files.Number(2));
            if (digests.insert(files.Text(1)).second)
            {
                Add(unique, files.Number(2));
            }
        }
    }
    auto shots = db.Prepare("SELECT game_id,bytes FROM screenshots");
    while (shots.Step())
    {
        if (selected.contains(shots.Text(0)))
        {
            Add(pictures, shots.Number(1));
        }
    }
    int streak = 0;
    for (auto day = begin; day < end; day += days(1))
    {
        streak = daily.contains(Date(day)) ? streak + 1 : 0;
        best = std::max(best, streak);
    }
}

Json Annual::Report(const YearFilter& filter)
{
    Json result;
    result["year"] = filter.year;
    result["offset_minutes"] = filter.offsetMinutes;
    result["seconds"] = total;
    result["sessions"] = count;
    result["longest_seconds"] = longest;
    result["streak_days"] = best;
    result["days"] = daily;
    result["weeks"] = weekly;
    result["months"] = monthly;
    result["devices"] = devices;
    result["tags"] = tags;
    result["developers"] = developers;
    result["completed"] = completed;
    result["completion_percent"] = ranks.empty() ? 0 : 100.0 * completed / static_cast<double>(ranks.size());
    result["ranking"] = std::move(ranks);
    result["storage"]["snapshot_bytes"] = logical;
    result["storage"]["unique_bytes"] = unique;
    result["storage"]["screenshot_bytes"] = pictures;
    return result;
}

std::string Escape(const std::string& text, bool html)
{
    std::string result;
    if (!html && text.find_first_not_of(" \t\r\n") != std::string::npos &&
        std::string_view("=+-@").find(text[text.find_first_not_of(" \t\r\n")]) != std::string_view::npos)
    {
        result += "'";
    }
    for (const auto c : text)
    {
        if (html && c == '<')
        {
            result += "&lt;";
        }
        else if (html && c == '&')
        {
            result += "&amp;";
        }
        else if (!html && c == '"')
        {
            result += "\"\"";
        }
        else
        {
            result += c;
        }
    }
    return result;
}
} // namespace

Result<nlohmann::json> Statistics(const Library& library, const YearFilter& filter)
{
    if (filter.year < 1000 || filter.year > 9998 || filter.offsetMinutes < -720 || filter.offsetMinutes > 840)
    {
        return Error(2, "INVALID_PERIOD", "请核对年份和 UTC 偏移分钟数");
    }
    auto result = storage::Invoke(library.File(), Access::Read,
                                  [&](Database& db)
                                  {
                                      Transaction tx(db, Access::Read);
                                      Annual data;
                                      data.Read(db, filter);
                                      return data.Report(filter);
                                  });
    // 与作品列表保持一致。首次打开空档案也能预览年度报告，且不会为查询建库。
    if (const auto* error = std::get_if<Error>(&result);
        error && error->code == "GAME_NOT_FOUND" && filter.game.empty())
    {
        return Annual().Report(filter);
    }
    return result;
}

std::string FormatReport(const Json& report, const std::string& format)
{
    if (format == "json")
    {
        return report.dump(2);
    }
    const bool html = format == "html";
    if (!html && format != "csv")
    {
        throw Error(2, "INVALID_FORMAT", "支持 json、html 和 csv");
    }
    std::ostringstream out;
    if (html)
    {
        out << "<!doctype html><html lang=en><meta charset=utf-8><meta name=viewport "
               "content='width=device-width,initial-scale=1'>"
               "<title>ATRIBOX · "
            << report.at("year")
            << "</title><style>body{background:#f5f8fc;color:#203652;"
               "font:16px system-ui;max-width:800px;margin:5vh auto;padding:1em}h1{color:#186cc9}"
               "table{width:100%;background:white;border-collapse:collapse}td,th{text-align:left;padding:"
               "12px;"
               "border-bottom:1px solid #deebfa}meter{width:60%;accent-color:#368ceb}</style><h1>ATRIBOX · "
            << report.at("year") << "</h1><p>" << report.at("seconds") << " s · " << report.at("sessions")
            << " sessions · " << report.at("completed") << "/" << report.at("ranking").size()
            << " completed · " << report.at("streak_days") << " day streak</p><h2>By month</h2>";
        for (const auto& [month, value] : report.at("months").items())
        {
            out << "<p>" << month << " <meter min=0 max=" << report.at("seconds") << " value=" << value
                << "></meter> " << value << " s</p>";
        }
        out << "<h2>Top games</h2><table><tr><th>Title<th>Seconds<th>Sessions<th>Completed";
    }
    else
    {
        out << "year,title,seconds,sessions,completed\r\n";
    }
    for (const auto& item : report.at("ranking"))
    {
        if (!html)
        {
            out << report.at("year") << ",\"";
        }
        const auto sep = html ? "<td>" : ",";
        out << (html ? "<tr><td>" : "") << Escape(item.at("title"), html) << (html ? "" : "\"") << sep
            << item.at("seconds") << sep << item.at("sessions") << sep << item.at("completed")
            << (html ? "" : "\r\n");
    }
    if (html)
    {
        out << "</table></html>";
    }
    return out.str();
}
} // namespace atri
