#pragma once

#include "application/library.hpp"
#include <nlohmann/json.hpp>

namespace atri
{
struct YearFilter
{
    int year = 0;
    int offsetMinutes = 0;
    std::vector<std::string> exclude;
    std::string game;
};

Result<nlohmann::json> Statistics(const Library& library, const YearFilter& filter);
std::string FormatReport(const nlohmann::json& report, const std::string& format);
} // namespace atri
