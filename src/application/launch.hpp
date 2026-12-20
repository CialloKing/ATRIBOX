#pragma once

#include "application/library.hpp"

namespace atri
{
struct LaunchRequest
{
    std::string installation_id;
    std::optional<std::int64_t> expected_revision;
    bool preview = false;
    bool confirmed = false;
};

struct LaunchInfo
{
    std::string game_id;
    std::int64_t revision;
    std::string edition;
    Installation installation;
    std::string working_directory;
    std::optional<std::uint32_t> pid;
    bool monitoring = false;
};

#ifdef _WIN32
Result<LaunchInfo> Launch(const Library& library, const std::string& id, const LaunchRequest& request);
#endif
} // namespace atri
