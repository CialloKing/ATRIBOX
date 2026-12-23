#pragma once

#include "application/sessions.hpp"
#include "platform/windows.hpp"

#include <atomic>
#include <functional>
#include <stop_token>

namespace atri::win
{
inline constexpr ULONGLONG monitorLimit = 10 * 60 * 1000;
using GameProcesses = std::map<DWORD, Handle>;
GameProcesses OpenGames(const Targets& targets);

struct FileActivity
{
    const Targets& targets;
    std::stop_token stop;
    std::function<void()> ready;
    GameProcesses processes;
    std::set<std::filesystem::path> paths;
    std::atomic_bool incomplete = false;
    ULONGLONG deadline = 0;
    HANDLE control = nullptr;

    void Attach();
    bool Active();
    void Record(const std::filesystem::path& path);
};

void TraceWrites(FileActivity& activity);
Handle RequestTrace();
void ReceiveWrites(HANDLE pipe, FileActivity& activity);
using ChangeFilter = std::function<bool(const std::filesystem::path&, const std::filesystem::path&)>;
void WatchChanges(FileActivity& activity, const std::vector<std::filesystem::path>& folders,
                  const ChangeFilter& include);
} // namespace atri::win
