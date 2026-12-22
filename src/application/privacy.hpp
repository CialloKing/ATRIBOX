#pragma once

#include "core/export.hpp"

#include "application/sync.hpp"

namespace atri
{
struct PrivacyRequest
{
    std::string action;
    std::string game;
    std::int64_t revision = 0;
    std::string remote;
    std::string installation;
    bool preview = false;
    bool confirmed = false;
};

ATRIBOX_API Result<std::int64_t> PrivacyGeneration(const std::filesystem::path& file);
ATRIBOX_API Result<Sync::Json> Privacy(const std::filesystem::path& file, const PrivacyRequest& request,
                                       const std::string& password);
} // namespace atri
