#pragma once

#include "core/export.hpp"

#include "application/library.hpp"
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

ATRIBOX_API Result<nlohmann::json> StorageReport(const Library& library, const GameSelection& filter,
                                                 bool scan);
ATRIBOX_API Result<nlohmann::json> Statistics(const Library& library, const YearFilter& filter);
ATRIBOX_API Result<nlohmann::json> TransferReport(const Library& library, const YearFilter& filter,
                                                  const std::string& remote = "");
ATRIBOX_API std::string FormatReport(const nlohmann::json& report, const std::string& format);
} // namespace atri
