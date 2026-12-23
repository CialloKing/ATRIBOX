#pragma once

#include "application/library.hpp"
#include <nlohmann/json.hpp>

namespace atri
{
struct UninstallRequest
{
    std::string game;
    std::string installation;
    std::int64_t revision = 0;
    std::vector<std::string> exclude;
    std::string plan;
    bool preview = false;
    bool confirmed = false;
};

ATRIBOX_API Result<nlohmann::json> Uninstall(const Library& library, const UninstallRequest& request);
} // namespace atri
