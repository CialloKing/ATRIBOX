#pragma once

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

Result<Sync::Json> Privacy(const std::filesystem::path& file, const PrivacyRequest& request,
                           const std::string& password);
} // namespace atri
