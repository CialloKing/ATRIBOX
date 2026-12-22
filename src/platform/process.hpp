#pragma once
#include "application/sessions.hpp"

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

#ifdef _WIN32
Result<ProcessResult> StartProcess(const std::filesystem::path& executable,
                                   const std::vector<std::string>& arguments,
                                   const std::filesystem::path& directory,
                                   const std::map<std::string, std::string>& environment, bool wait);
Result<bool> StopProcess(ProcessIdentity process);
bool ProcessMatches(ProcessIdentity process);
#endif

#ifdef _WIN32
Result<ProcessGroups> RunningPrograms(const Targets& targets, bool strict = false,
                                      std::set<std::string>* installations = nullptr);
bool ActivateGameWindow(const std::set<std::string>& identities);
std::int64_t AwakeMilliseconds();
#endif
} // namespace atri
