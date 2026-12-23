#pragma once

#include "core/result.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>

namespace atri::bangumi
{
using Json = nlohmann::json;

ATRIBOX_API Result<Json> Account(const std::filesystem::path& file, const std::string& action,
                                 bool confirmed = false);
} // namespace atri::bangumi
