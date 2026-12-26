#pragma once

#include "core/export.hpp"

#include "application/library.hpp"
#include <chrono>
#include <map>
#include <nlohmann/json.hpp>

namespace atri
{
struct GameSelection
{
    std::vector<std::string> exclude;
    std::string game;
};

struct YearFilter : GameSelection
{
    int year = 0;
    int offsetMinutes = 0;
};

struct PlayEntry
{
    std::string title;
    std::int64_t seconds;
    std::chrono::sys_seconds start;
};

struct PlayOverview
{
    std::int64_t total = 0;
    std::map<std::string, int> statuses;
    std::map<std::chrono::sys_days, std::int64_t> daily;
    std::vector<PlayEntry> ranking, recent;
};

// through 是按统计偏移换算的日历日期。热力图与跨年滚动窗口共用同一份逐日合计。
ATRIBOX_API Result<PlayOverview> Overview(const Library& library, const YearFilter& filter,
                                          std::chrono::sys_days through, int length);

ATRIBOX_API Result<nlohmann::json> StorageReport(const Library& library, const GameSelection& filter,
                                                 bool scan);
ATRIBOX_API Result<nlohmann::json> Statistics(const Library& library, const YearFilter& filter);
ATRIBOX_API Result<nlohmann::json> TransferReport(const Library& library, const YearFilter& filter,
                                                  const std::string& remote = "");
ATRIBOX_API std::string FormatReport(const nlohmann::json& report, const std::string& format);
} // namespace atri
