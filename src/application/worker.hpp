#pragma once

#include "core/result.hpp"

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
    Stop
};

struct WorkerStatus
{
    std::uint32_t pid = 0;
    std::size_t active = 0;
    bool persistent = false;
};

#ifdef _WIN32
Result<WorkerStatus> ControlWorker(const std::filesystem::path& file, WorkerAction action);
Result<bool> RunWorker(const std::filesystem::path& file, bool persistent);
#endif
} // namespace atri
