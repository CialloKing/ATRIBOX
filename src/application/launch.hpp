#pragma once

#include "core/export.hpp"

#include "application/library.hpp"

namespace atri
{
enum class RunState
{
    Idle,
    Starting,
    Running
};

struct LaunchRequest
{
    std::string installation_id;
    std::optional<std::int64_t> expected_revision;
    bool preview = false;
    bool confirmed = false;
    std::string preset_id;
    std::string preset_review;
};

struct LaunchInfo
{
    std::string game_id;
    std::int64_t revision;
    std::string edition;
    Installation installation;
    std::string preset_id;
    std::string preset_name;
    std::string preset_review;
    std::string working_directory;
    std::optional<std::uint32_t> pid;
    bool monitoring = false;
    RunState state = RunState::Idle;
};

#if defined(_WIN32) || defined(__unix__) || defined(__APPLE__)
ATRIBOX_API Result<RunState> GameState(const Library& library, const std::string& installation,
                                       bool activate = false);
ATRIBOX_API Result<LaunchInfo> Launch(const Library& library, const std::string& id,
                                      const LaunchRequest& request);
#endif
} // namespace atri
