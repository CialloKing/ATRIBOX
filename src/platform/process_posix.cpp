#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif

#include "platform/process.hpp"

#include "application/store.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <spawn.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <libproc.h>
#endif

extern char** environ;

namespace atri
{
namespace
{
namespace fs = std::filesystem;

std::uint64_t Created(pid_t pid)
{
    // Store the OS start timestamp with the PID so a reused PID cannot match the old launch.
#ifdef __APPLE__
    proc_bsdinfo info{};
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != sizeof(info))
    {
        throw Error(5, "PROCESS_UNVERIFIED", "无法确认本机进程身份");
    }
    return static_cast<std::uint64_t>(info.pbi_start_tvsec) * 1000000 + info.pbi_start_tvusec;
#else
    std::ifstream input("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(input, line))
    {
        throw Error(5, "PROCESS_UNVERIFIED", "无法确认本机进程身份");
    }
    const auto end = line.rfind(')');
    if (end == std::string::npos)
    {
        throw Error(5, "PROCESS_UNVERIFIED", "无法解析本机进程身份");
    }
    std::istringstream fields(line.substr(end + 2));
    std::string value;
    for (int field = 3; field <= 22; ++field)
    {
        if (!(fields >> value))
        {
            throw Error(5, "PROCESS_UNVERIFIED", "无法解析本机进程身份");
        }
    }
    try
    {
        return std::stoull(value);
    }
    catch (const std::exception&)
    {
        throw Error(5, "PROCESS_UNVERIFIED", "无法解析本机进程身份");
    }
#endif
}

bool SameUser(pid_t pid)
{
#ifdef __APPLE__
    proc_bsdinfo info{};
    return proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) == sizeof(info) &&
           info.pbi_uid == getuid();
#else
    struct stat status{};
    return stat(("/proc/" + std::to_string(pid)).c_str(), &status) == 0 && status.st_uid == getuid();
#endif
}

fs::path Executable(pid_t pid)
{
#ifdef __APPLE__
    std::vector<char> path(PROC_PIDPATHINFO_MAXSIZE);
    const auto length = proc_pidpath(pid, path.data(), static_cast<std::uint32_t>(path.size()));
    if (length <= 0)
    {
        return {};
    }
    return fs::u8path(path.data());
#else
    std::error_code error;
    const auto path = fs::read_symlink("/proc/" + std::to_string(pid) + "/exe", error);
    return error ? fs::path{} : path;
#endif
}

std::vector<pid_t> Processes()
{
    std::vector<pid_t> result;
#ifdef __APPLE__
    const auto required = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
    if (required <= 0)
    {
        throw Error(9, "PROCESS_SCAN_FAILED", "无法读取本机进程列表", true);
    }
    result.resize(static_cast<std::size_t>(required) / sizeof(pid_t) + 128);
    const auto count =
        proc_listpids(PROC_ALL_PIDS, 0, result.data(), static_cast<int>(result.size() * sizeof(pid_t)));
    if (count < 0)
    {
        throw Error(9, "PROCESS_SCAN_FAILED", "无法读取本机进程列表", true);
    }
    result.resize(static_cast<std::size_t>(count) / sizeof(pid_t));
#else
    std::error_code error;
    for (const auto& entry : fs::directory_iterator("/proc", error))
    {
        const auto name = entry.path().filename().string();
        if (name.empty() || !std::ranges::all_of(name,
                                                 [](unsigned char character)
                                                 {
                                                     return character >= '0' && character <= '9';
                                                 }))
        {
            continue;
        }
        try
        {
            result.push_back(static_cast<pid_t>(std::stol(name)));
        }
        catch (const std::exception&)
        {
        }
    }
    if (error)
    {
        throw Error(9, "PROCESS_SCAN_FAILED", "无法读取本机进程列表", true);
    }
#endif
    return result;
}

std::vector<std::string> Environment(const std::map<std::string, std::string>& changes)
{
    std::map<std::string, std::string> values;
    for (auto** entry = environ; entry && *entry; ++entry)
    {
        const std::string value(*entry);
        const auto delimiter = value.find('=');
        if (delimiter != std::string::npos)
        {
            values[value.substr(0, delimiter)] = value.substr(delimiter + 1);
        }
    }
    for (const auto& [key, value] : changes)
    {
        if (key.empty() || key.find('=') != std::string::npos || key.find('\0') != std::string::npos ||
            value.find('\0') != std::string::npos)
        {
            throw Error(2, "INVALID_ENVIRONMENT", "环境变量名称或内容无效");
        }
        values[key] = value;
    }
    std::vector<std::string> result;
    result.reserve(values.size());
    for (const auto& [key, value] : values)
    {
        result.push_back(key + "=" + value);
    }
    return result;
}

std::vector<char*> Pointers(const std::vector<std::string>& values)
{
    std::vector<char*> result;
    result.reserve(values.size() + 1);
    for (const auto& value : values)
    {
        result.push_back(const_cast<char*>(value.c_str()));
    }
    result.push_back(nullptr);
    return result;
}

std::string Key(pid_t pid, std::uint64_t created)
{
    return std::to_string(pid) + ":" + std::to_string(created);
}

int SetWorkingDirectory(posix_spawn_file_actions_t* actions, const char* directory)
{
#ifdef __APPLE__
#if defined(__MAC_OS_X_VERSION_MAX_ALLOWED) && __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (__builtin_available(macOS 26.0, *))
    {
        return posix_spawn_file_actions_addchdir(actions, directory);
    }
#endif
    // Keep compatibility with deployment targets older than the SDK's standard addchdir entry point.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    const auto result = posix_spawn_file_actions_addchdir_np(actions, directory);
#pragma clang diagnostic pop
    return result;
#else
    return posix_spawn_file_actions_addchdir_np(actions, directory);
#endif
}

Error SpawnFailure(int native)
{
    if (native == EACCES || native == EPERM)
    {
        return Error(5, "PROCESS_PERMISSION_DENIED", "系统拒绝启动本机程序，请检查执行权限");
    }
    return Error(1, "PROCESS_START_FAILED", "无法启动本机程序，请检查路径和权限");
}

class SpawnActions
{
  public:
    SpawnActions() : status_(posix_spawn_file_actions_init(&actions_))
    {
    }

    ~SpawnActions()
    {
        if (status_ == 0)
        {
            posix_spawn_file_actions_destroy(&actions_);
        }
    }

    SpawnActions(const SpawnActions&) = delete;
    SpawnActions& operator=(const SpawnActions&) = delete;

    int Status() const
    {
        return status_;
    }

    posix_spawn_file_actions_t* Get()
    {
        return &actions_;
    }

  private:
    posix_spawn_file_actions_t actions_{};
    int status_;
};
} // namespace

Result<ProcessResult> StartProcess(const std::filesystem::path& executable,
                                   const std::vector<std::string>& arguments,
                                   const std::filesystem::path& directory,
                                   const std::map<std::string, std::string>& environment, bool wait)
{
    SpawnActions actions;
    if (actions.Status() != 0)
    {
        return Error(1, "PROCESS_START_FAILED", "无法准备本机进程启动参数");
    }
    if (!directory.empty() && SetWorkingDirectory(actions.Get(), directory.c_str()) != 0)
    {
        return Error(9, "WORKING_DIRECTORY_UNAVAILABLE", "无法设置辅助程序工作目录");
    }
    try
    {
        std::vector<std::string> values;
        values.reserve(arguments.size() + 1);
        values.push_back(executable.string());
        values.insert(values.end(), arguments.begin(), arguments.end());
        auto argv = Pointers(values);
        const auto envValues = Environment(environment);
        auto envp = Pointers(envValues);
        pid_t pid = 0;
        // posix_spawn applies the working directory without forking into Qt's multithreaded process.
        const auto result =
            posix_spawn(&pid, executable.c_str(), actions.Get(), nullptr, argv.data(), envp.data());
        if (result != 0)
        {
            return SpawnFailure(result);
        }
        ProcessResult started;
        started.process.pid = static_cast<std::uint32_t>(pid);
        try
        {
            started.process.created = Created(pid);
        }
        catch (const Error&)
        {
            started.process.created = 0;
        }
        if (wait)
        {
            int status = 0;
            pid_t waited = 0;
            do
            {
                waited = waitpid(pid, &status, 0);
            } while (waited < 0 && errno == EINTR);
            if (waited != pid)
            {
                return Error(1, "PROCESS_WAIT_FAILED", "等待辅助程序结束失败");
            }
            if (WIFEXITED(status))
            {
                started.exit_code = static_cast<std::uint32_t>(WEXITSTATUS(status));
            }
            else if (WIFSIGNALED(status))
            {
                started.exit_code = static_cast<std::uint32_t>(128 + WTERMSIG(status));
            }
            else
            {
                return Error(1, "PROCESS_WAIT_FAILED", "无法读取辅助程序退出状态");
            }
        }
        return started;
    }
    catch (const Error& error)
    {
        return error;
    }
}

Result<ProcessGroups> RunningPrograms(const Targets& targets, bool strict,
                                      std::set<std::string>* installations)
{
    ProcessGroups running;
    if (targets.empty())
    {
        return running;
    }
    try
    {
        std::map<std::string, const TrackTarget*> programs;
        for (const auto& target : targets)
        {
            std::error_code error;
            const auto path = fs::canonical(FromUtf8(target.executable), error);
            if (!error)
            {
                programs[storage::PathKey(path)] = &target;
            }
        }
        for (const auto pid : Processes())
        {
            if (pid <= 0 || !SameUser(pid))
            {
                continue;
            }
            const auto path = Executable(pid);
            if (path.empty())
            {
                continue;
            }
            std::error_code error;
            const auto canonical = fs::canonical(path, error);
            if (error)
            {
                continue;
            }
            // Exact canonical paths avoid treating another same-named program as this installation.
            const auto match = programs.find(storage::PathKey(canonical));
            if (match == programs.end())
            {
                continue;
            }
            std::uint64_t created = 0;
            try
            {
                created = Created(pid);
            }
            catch (const Error&)
            {
                if (strict)
                {
                    return Error(5, "PROCESS_UNVERIFIED", "无法确认游戏进程状态，已禁止覆盖");
                }
                continue;
            }
            if (created == 0)
            {
                if (strict)
                {
                    return Error(5, "PROCESS_UNVERIFIED", "无法确认游戏进程状态，已禁止覆盖");
                }
                continue;
            }
            if (installations)
            {
                installations->insert(match->second->installation_id);
            }
            running[match->second->edition_id].insert(Key(pid, created));
        }
        return running;
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "PROCESS_SCAN_FAILED", "无法读取本机游戏进程", true);
    }
}
} // namespace atri
