#pragma once

#include "core/result.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>

namespace atri
{
struct DeviceRequest
{
    std::string action;
    std::string id;
    std::string name;
    std::string from;
    bool preview = false;
    bool confirmed = false;
};

ATRIBOX_API Result<nlohmann::json> Devices(const std::filesystem::path& file, const DeviceRequest& request);
} // namespace atri
