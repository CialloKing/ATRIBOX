#pragma once

#include "application/sessions.hpp"
#include "core/export.hpp"

#include <map>
#include <optional>
#include <vector>

namespace atri
{
struct ProcessIdentity
{
    std::uint32_t pid = 0;
    std::uint64_t created = 0;
};

struct ProcessResult
{
    ProcessIdentity process;
    std::optional<std::uint32_t> exit_code;
};

#if defined(_WIN32) || defined(__unix__) || defined(__APPLE__)
ATRIBOX_API Result<ProcessResult> StartProcess(const std::filesystem::path& executable,
                                               const std::vector<std::string>& arguments,
                                               const std::filesystem::path& directory,
                                               const std::map<std::string, std::string>& environment,
                                               bool wait);
#endif

#ifdef _WIN32
Result<ProcessResult> StartElevatedGame(const std::filesystem::path& executable,
                                        const std::vector<std::string>& arguments,
                                        const std::filesystem::path& directory);
ATRIBOX_API Result<bool> StopProcess(ProcessIdentity process);
ATRIBOX_API bool ProcessMatches(ProcessIdentity process);
#endif

#if defined(_WIN32) || defined(__unix__) || defined(__APPLE__)
ATRIBOX_API Result<ProcessGroups> RunningPrograms(const Targets& targets, bool strict = false,
                                                  std::set<std::string>* installations = nullptr);
#endif

#ifdef _WIN32
ATRIBOX_API bool ActivateGameWindow(const std::set<std::string>& identities);
ATRIBOX_API std::int64_t AwakeMilliseconds();
#endif
} // namespace atri
