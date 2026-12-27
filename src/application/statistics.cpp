#include "application/statistics.hpp"
#include "application/game_transfer.hpp"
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

    template <class Visit> void EachDay(sys_days begin, sys_days end, Visit visit) const
    {
        for (auto day = std::max(begin, floor<days>(start)); day < end && day < finish; day += days(1))
        {
            if (const auto part = Elapsed(day + days(1)) - Elapsed(day))
            {
                visit(day, part);
            }
        }
    }
};

struct Stored
{
    std::set<std::string> digests;
    std::int64_t logical = 0, unique = 0, pictures = 0;

    void File(const std::string& digest, std::int64_t bytes)
    {
        Add(logical, bytes);
        if (digests.insert(digest).second)
        {
            Add(unique, bytes);
        }
    }

    Json Report() const
    {
        Json row;
        row["snapshot_bytes"] = logical;
        row["unique_bytes"] = unique;
        row["screenshot_bytes"] = pictures;
        return row;
    }
};

using Selection = std::map<std::string, TotalsByGame>;

Selection Select(Database& db, const GameSelection& filter)
{
    const std::set<std::string> excluded(filter.exclude.begin(), filter.exclude.end());
    Selection selected;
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
    return selected;
}

Stored ReadStorage(Database& db, const Selection& selected, std::map<std::string, Stored>* details = nullptr)
{
    Stored total;
    auto files = db.Prepare(
        "SELECT e.game_id,json_extract(f.value,'$.digest'),json_extract(f.value,'$.size') "
        "FROM snapshots s JOIN editions e ON e.id=s.edition_id, json_each(s.manifest,'$.entries') f");
    while (files.Step())
    {
        const auto id = files.Text(0);
        if (selected.contains(id))
        {
            total.File(files.Text(1), files.Number(2));
            if (details)
            {
                (*details)[id].File(files.Text(1), files.Number(2));
            }
        }
    }
    auto shots = db.Prepare("SELECT game_id,bytes FROM screenshots");
    while (shots.Step())
    {
        const auto id = shots.Text(0);
        if (selected.contains(id))
        {
            Add(total.pictures, shots.Number(1));
            if (details)
            {
                Add((*details)[id].pictures, shots.Number(1));
            }
        }
    }
    return total;
}

void MeasureInstallations(Database& db, Json& report)
{
    namespace fs = std::filesystem;
    const auto profile = fs::canonical(db.File()).parent_path();
    auto& games = report.at("games");
    std::map<std::string, int> roots;
    std::map<std::string, std::string> installations;
    auto protect = [&](fs::path path)
    {
        path.make_preferred();
        while (path.has_relative_path())
        {
            ++roots[storage::PathKey(path)];
            path = path.parent_path();
        }
    };
    {
        // 只按已登记路径判断目录重叠，不访问未选作品、目标或密钥。
        auto rows = db.Prepare("SELECT e.game_id,i.id,i.executable FROM local_installations i "
                               "JOIN editions e ON e.id=i.edition_id");
        while (rows.Step())
        {
            protect(FromUtf8(rows.Text(2)).parent_path());
            if (games.contains(rows.Text(0)))
            {
                installations.emplace(rows.Text(1), rows.Text(0));
            }
        }
        auto paths = db.Prepare("SELECT location FROM remotes WHERE kind IN ('local','smb','git') "
                                "UNION ALL SELECT json_extract(options,'$.key_file') FROM remotes "
                                "WHERE json_type(options,'$.key_file')='text'");
        while (paths.Step())
        {
            const auto path = FromUtf8(paths.Text(0));
            if (path.is_absolute())
            {
                protect(path);
            }
        }
    }
    std::map<std::string, std::uint64_t> sizes;
    std::set<std::string> unknown;
    for (const auto& [installation, id] : installations)
    {
        try
        {
            auto scope = save::Load(db, db.File(), installation, false);
            const auto root = scope.executable.parent_path().make_preferred();
            if (scope.game != id || roots[storage::PathKey(root)] != 1)
            {
                unknown.insert(id);
                continue;
            }
            if (scope.revision)
            {
                save::Resolve(scope, db.File());
            }
            sizes[id] += sync::GameSize(scope, profile);
        }
        catch (const Error&)
        {
            unknown.insert(id);
        }
        catch (const fs::filesystem_error&)
        {
            unknown.insert(id);
        }
    }
    std::uint64_t total = 0;
    for (auto& [id, row] : games.items())
    {
        if (!unknown.contains(id))
        {
            row["game_bytes"] = sizes[id];
            total += sizes[id];
        }
    }
    if (unknown.empty())
    {
        report["game_bytes"] = total;
    }
    // 扫描可能耗时，不能用长读事务挡住新的隐私设置。
    if (storage::ContainsPrivateData(db, games.dump()))
    {
        throw Error(5, "PERMISSION_DENIED", "作品可见性已变化，请刷新统计");
    }
}

Json EmptyStorage(bool scan)
{
    auto result = Stored().Report();
    result["game_bytes"] = scan ? Json(0) : Json(nullptr);
    result["games"] = Json::object();
    return result;
}

struct Annual
{
    Totals daily, weekly, monthly, devices, tags, developers;
    std::int64_t total = 0, longest = 0;
    Stored stored;
    int count = 0, completed = 0, best = 0;
    Json ranks = Json::array();

    void Read(Database& db, const YearFilter& filter);
    Json Report(const YearFilter& filter);
};

auto RecordedSessions(Database& db)
{
    return db.Prepare(R"sql(
        SELECT e.game_id,device_id,round(unixepoch(started_at,'subsec')*1000),
               round(unixepoch(checked_at,'subsec')*1000),elapsed_ms/1000,pauses,
               CASE WHEN pauses<>'[]' THEN coalesce(
                   (SELECT elapsed_ms FROM session_edits WHERE session_id=s.id AND revision=1),
                   s.elapsed_ms) END
          FROM sessions s JOIN editions e ON e.id=s.edition_id
         WHERE s.state<>'deleted' AND elapsed_ms>=1000
    )sql");
}

PlayOverview ReadOverview(Database& db, const YearFilter& filter, sys_days through, int length)
{
    const auto end = through + days(1);
    const auto begin = end - days(length);
    const auto first = std::min(begin, sys_days(year(filter.year) / January / 1));
    auto selected = Select(db, filter);
    PlayOverview view;
    // 客户端累计值没有逐日分布，不能分配到某天、年度或最近游玩排行。
    auto imported = storage::SteamTimes(db, filter.game);
    while (imported.Step())
    {
        if (selected.contains(imported.Text(0)))
        {
            Add(view.total, imported.Number(2));
        }
    }
    auto sessions = RecordedSessions(db);
    while (sessions.Step())
    {
        const auto found = selected.find(sessions.Text(0));
        if (found == selected.end())
        {
            continue;
        }
        Add(view.total, sessions.Number(4));
        const SessionSpan span(sessions, filter.offsetMinutes);
        if (span.finish <= first || span.start >= end)
        {
            continue;
        }
        span.EachDay(first, end,
                     [&](sys_days day, std::int64_t part)
                     {
                         Add(view.daily[day], part);
                     });
        const auto amount = span.Elapsed(end) - span.Elapsed(begin);
        if (!amount)
        {
            continue;
        }
        auto& item = found->second;
        Add(item.seconds, amount);
        // 只保留最近五次会话，跨边界的会话只显示窗口内的有效秒数。
        const auto start = floor<seconds>(span.start) - minutes(filter.offsetMinutes);
        auto& recent = view.recent;
        const auto at = std::ranges::upper_bound(recent, start, std::greater(), &PlayEntry::start);
        if (recent.size() < 5 || at != recent.end())
        {
            recent.emplace(at, item.game.title, amount, start);
            if (recent.size() > 5)
            {
                recent.pop_back();
            }
        }
    }
    for (const auto& [id, item] : selected)
    {
        ++view.statuses[item.game.status];
        if (item.seconds)
        {
            view.ranking.emplace_back(item.game.title, item.seconds, sys_seconds());
        }
    }
    std::ranges::stable_sort(view.ranking, std::greater(), &PlayEntry::seconds);
    return view;
}

void Annual::Read(Database& db, const YearFilter& filter)
{
    const sys_days begin(year(filter.year) / January / 1);
    const sys_days end(year(filter.year + 1) / January / 1);
    auto selected = Select(db, filter);
    auto sessions = RecordedSessions(db);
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
        span.EachDay(begin, end,
                     [&](sys_days day, std::int64_t part)
                     {
                         const auto date = Date(day);
                         Add(daily[date], part);
                         Add(weekly[Date(day - days(weekday(day).iso_encoding() - 1))], part);
                         Add(monthly[date.substr(0, 7)], part);
                     });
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
    stored = ReadStorage(db, selected);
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
    result["storage"] = stored.Report();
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

Result<Json> StorageReport(const Library& library, const GameSelection& filter, bool scan)
{
    auto result = storage::Invoke(library.File(), Access::Read,
                                  [&](Database& db)
                                  {
                                      Json report;
                                      {
                                          Transaction tx(db, Access::Read);
                                          const auto selected = Select(db, filter);
                                          std::map<std::string, Stored> details;
                                          report = ReadStorage(db, selected, &details).Report();
                                          report["game_bytes"] = nullptr;
                                          auto& games = report["games"] = Json::object();
                                          for (const auto& [id, item] : selected)
                                          {
                                              auto& row = games[id] = details[id].Report();
                                              row["title"] = item.game.title;
                                              row["game_bytes"] = nullptr;
                                          }
                                      }
                                      if (scan)
                                      {
                                          MeasureInstallations(db, report);
                                      }
                                      return report;
                                  });
    if (const auto* error = std::get_if<Error>(&result);
        error && error->code == "GAME_NOT_FOUND" && filter.game.empty())
    {
        return EmptyStorage(scan);
    }
    return result;
}

Result<PlayOverview> Overview(const Library& library, const YearFilter& filter, sys_days through, int length)
{
    if (length < 1 || length > 366 || filter.year < 1000 || filter.year > 9998 ||
        year_month_day(through).year() != year(filter.year) || filter.offsetMinutes < -720 ||
        filter.offsetMinutes > 840)
    {
        return Error(2, "INVALID_PERIOD", "请核对统计日期、天数和 UTC 偏移分钟数");
    }
    auto result = storage::Invoke(library.File(), Access::Read,
                                  [&](Database& db)
                                  {
                                      Transaction tx(db, Access::Read);
                                      return ReadOverview(db, filter, through, length);
                                  });
    if (const auto* error = std::get_if<Error>(&result);
        error && error->code == "GAME_NOT_FOUND" && filter.game.empty())
    {
        return PlayOverview();
    }
    return result;
}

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
