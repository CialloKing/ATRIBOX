#pragma once

#include "core/export.hpp"

#include "core/result.hpp"
#include "platform/process.hpp"
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>

namespace atri
{
enum class WorkerAction
{
    Status,
    Start,
    Ensure,
    Checkpoint,
    Stop,
    Register,
    UntilIdle
};

struct WorkerStatus
{
    std::uint32_t pid = 0;
    std::size_t active = 0;
    bool persistent = false;
};

#ifdef _WIN32
ATRIBOX_API Result<WorkerStatus> ControlWorker(const std::filesystem::path& file, WorkerAction action,
                                               const nlohmann::json& payload = nlohmann::json::object());
ATRIBOX_API Result<bool> RunWorker(const std::filesystem::path& file, bool persistent);
#endif
} // namespace atri
