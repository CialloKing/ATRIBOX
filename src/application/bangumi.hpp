#pragma once

#include "core/result.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>
#include <stop_token>
#include <vector>

namespace atri::bangumi
{
using Json = nlohmann::json;

ATRIBOX_API Result<Json> Account(const std::filesystem::path& file, const std::string& action,
                                 bool confirmed = false, std::stop_token stop = std::stop_token());
ATRIBOX_API Result<Json> Authorize(const std::filesystem::path& file, std::int64_t user,
                                   const std::vector<std::string>& fields, bool confirmed);

struct Selection
{
    std::string game;
    std::string field;
    std::string direction;
};

struct Request
{
    std::string plan;
    std::vector<Selection> selected;
    bool confirmed = false;
    std::stop_token stop;
};

ATRIBOX_API Result<Json> Preview(const std::filesystem::path& file, std::stop_token stop = std::stop_token());
ATRIBOX_API Result<Json> Apply(const std::filesystem::path& file, const Request& request);
} // namespace atri::bangumi
