#include "platform/file_monitor.hpp"
#include "platform/process.hpp"

#include "application/store.hpp"
#include "core/path.hpp"
#include "platform/windows.hpp"

#include <cwchar>
#include <map>
#include <string>
#include <vector>

#include <objbase.h>
#include <shellapi.h>
#include <tlhelp32.h>

namespace atri
{
namespace
{
std::string ProcessKey(HANDLE process, DWORD pid)
{
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
    {
        return "";
    }
    const auto stamp = (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    return std::to_string(pid) + ":" + std::to_string(stamp);
}
} // namespace

bool ActivateGameWindow(const std::set<std::string>& identities)
{
    struct Search
    {
        const std::set<std::string>& keys;
        bool activated = false;
    };
    Search search(identities);
    EnumWindows(
        [](HWND window, LPARAM data) -> BOOL
        {
            if (!IsWindowVisible(window) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
            {
                return TRUE;
            }
            auto& match = *reinterpret_cast<Search*>(data);
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            // 进程列表与窗口枚举并非原子操作，切换前再次核对创建时刻。
            auto process = win::Own(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            if (!process || !match.keys.contains(ProcessKey(process.get(), pid)))
            {
                return TRUE;
            }
            if (IsIconic(window))
            {
                ShowWindowAsync(window, SW_RESTORE);
            }
            match.activated = SetForegroundWindow(window) != FALSE;
            return !match.activated;
        },
        reinterpret_cast<LPARAM>(&search));
    return search.activated;
}

std::int64_t AwakeMilliseconds()
{
    ULONGLONG ticks = 0;
    if (!QueryUnbiasedInterruptTime(&ticks))
    {
        throw Error(1, "CLOCK_UNAVAILABLE", "无法读取排除休眠的系统计时器");
    }
    return static_cast<std::int64_t>(ticks / 10000);
}

namespace
{
Result<ProcessGroups> ScanPrograms(const Targets& targets, bool strict, std::set<std::string>* installations,
                                   win::GameProcesses* handles)
{
    ProcessGroups running;
    if (targets.empty())
    {
        return running;
    }
    try
    {
        std::set<std::string> names;
        std::map<std::string, const TrackTarget*> programs;
        for (const auto& target : targets)
        {
            const auto path = FromUtf8(target.executable);
            names.insert(storage::PathKey(path.filename()));
            programs[storage::PathKey(path)] = &target;
        }
        auto snapshot = win::Own(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
        auto entry = PROCESSENTRY32W();
        entry.dwSize = sizeof(entry);
        if (!snapshot || !Process32FirstW(snapshot.get(), &entry))
        {
            return Error(9, "PROCESS_SCAN_FAILED", "无法读取进程列表", true);
        }
        std::wstring image(32768, L'\0');
        do
        {
            // 文件名仅用于缩小查询范围，不能据此给另一个同名程序计时。
            if (!names.contains(storage::PathKey(entry.szExeFile)))
            {
                continue;
            }
            const DWORD access = PROCESS_QUERY_LIMITED_INFORMATION | (handles ? SYNCHRONIZE : 0);
            auto process = win::Own(OpenProcess(access, FALSE, entry.th32ProcessID));
            DWORD length = static_cast<DWORD>(image.size());
            if (!process || !QueryFullProcessImageNameW(process.get(), 0, image.data(), &length))
            {
                if (strict && GetLastError() != ERROR_INVALID_PARAMETER)
                {
                    return Error(5, "PROCESS_UNVERIFIED", "无法确认同名程序的路径，已禁止覆盖");
                }
                continue;
            }
            const auto match = programs.find(storage::PathKey(image.substr(0, length)));
            if (match == programs.end() || (!strict && !win::IsCurrentUser(process.get())))
            {
                continue;
            }
            const auto key = ProcessKey(process.get(), entry.th32ProcessID);
            if (!key.empty())
            {
                if (installations)
                {
                    installations->insert(match->second->installation_id);
                }
                running[match->second->edition_id].insert(key);
                if (handles)
                {
                    // 交给监控方的是核对过用户和路径的同一个进程，避免重新按 PID 打开。
                    handles->emplace(entry.th32ProcessID, std::move(process));
                }
            }
            else if (strict)
            {
                return Error(5, "PROCESS_UNVERIFIED", "无法确认游戏进程状态，已禁止覆盖");
            }
        } while (Process32NextW(snapshot.get(), &entry));
        if (GetLastError() != ERROR_NO_MORE_FILES)
        {
            return Error(9, "PROCESS_SCAN_FAILED", "进程列表读取中断", true);
        }
        return running;
    }
    catch (const Error& error)
    {
        return error;
    }
}
} // namespace

Result<ProcessGroups> RunningPrograms(const Targets& targets, bool strict,
                                      std::set<std::string>* installations)
{
    return ScanPrograms(targets, strict, installations, nullptr);
}

win::GameProcesses win::OpenGames(const Targets& targets)
{
    GameProcesses handles;
    const auto result = ScanPrograms(targets, false, nullptr, &handles);
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    return handles;
}

namespace
{
std::uint64_t Created(HANDLE process)
{
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
    {
        throw Error(5, "PROCESS_UNVERIFIED", "无法确认子进程身份");
    }
    return (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
}

std::wstring Quote(std::wstring_view value)
{
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const auto character : value)
    {
        if (character == L'\\')
        {
            ++slashes;
            continue;
        }
        result.append(character == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        result += character;
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

std::wstring Parameters(const std::vector<std::string>& arguments)
{
    std::wstring result;
    for (const auto& argument : arguments)
    {
        if (!result.empty())
        {
            result += L' ';
        }
        result += Quote(FromUtf8(argument).native());
    }
    return result;
}

struct EnvironmentLess
{
    bool operator()(const std::wstring& left, const std::wstring& right) const
    {
        return CompareStringOrdinal(left.data(), static_cast<int>(left.size()), right.data(),
                                    static_cast<int>(right.size()), TRUE) == CSTR_LESS_THAN;
    }
};

std::wstring Environment(const std::map<std::string, std::string>& changes)
{
    std::map<std::wstring, std::wstring, EnvironmentLess> values;
    auto block = std::unique_ptr<wchar_t, decltype(&FreeEnvironmentStringsW)>(GetEnvironmentStringsW(),
                                                                              FreeEnvironmentStringsW);
    if (!block)
    {
        throw Error(9, "ENVIRONMENT_UNAVAILABLE", "无法读取当前进程环境");
    }
    for (auto* entry = block.get(); *entry; entry += wcslen(entry) + 1)
    {
        const auto delimiter = wcschr(entry + (entry[0] == L'='), L'=');
        if (delimiter)
        {
            values[std::wstring(entry, delimiter)] = delimiter + 1;
        }
    }
    for (const auto& [key, value] : changes)
    {
        values[FromUtf8(key).wstring()] = FromUtf8(value).wstring();
    }
    std::wstring result;
    for (const auto& [key, value] : values)
    {
        result += key + L"=" + value + L'\0';
    }
    result += L'\0';
    return result;
}

Error Failure(const char* code, const char* message, DWORD native)
{
    return Error(native == ERROR_ACCESS_DENIED || native == ERROR_ELEVATION_REQUIRED ? 5 : 1, code, message);
}
} // namespace

Result<ProcessResult> StartProcess(const std::filesystem::path& executable,
                                   const std::vector<std::string>& arguments,
                                   const std::filesystem::path& directory,
                                   const std::map<std::string, std::string>& environment, bool wait)
{
    try
    {
        std::wstring command = Quote(executable.native());
        if (!arguments.empty())
        {
            command += L" " + Parameters(arguments);
        }
        auto block = Environment(environment);
        auto startup = STARTUPINFOW();
        startup.cb = sizeof(startup);
        auto process = PROCESS_INFORMATION();
        if (!CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, block.data(),
                            directory.empty() ? nullptr : directory.c_str(), &startup, &process))
        {
            return Failure("PROCESS_START_FAILED", "无法启动本机程序，请检查路径和权限", GetLastError());
        }
        auto thread = win::Own(process.hThread);
        auto child = win::Own(process.hProcess);
        ProcessResult result;
        result.process = ProcessIdentity(process.dwProcessId, Created(child.get()));
        if (wait)
        {
            if (WaitForSingleObject(child.get(), INFINITE) != WAIT_OBJECT_0)
            {
                return Failure("PROCESS_WAIT_FAILED", "等待辅助程序结束失败", GetLastError());
            }
            DWORD code = 0;
            if (!GetExitCodeProcess(child.get(), &code))
            {
                return Failure("PROCESS_WAIT_FAILED", "无法读取辅助程序退出码", GetLastError());
            }
            result.exit_code = code;
        }
        return result;
    }
    catch (const Error& error)
    {
        return error;
    }
}

Result<ProcessResult> StartElevatedGame(const std::filesystem::path& executable,
                                        const std::vector<std::string>& arguments,
                                        const std::filesystem::path& directory)
{
    const auto parameters = Parameters(arguments);
    auto open = SHELLEXECUTEINFOW();
    open.cbSize = sizeof(open);
    open.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    open.lpVerb = L"runas";
    open.lpFile = executable.c_str();
    open.lpDirectory = directory.c_str();
    open.lpParameters = parameters.empty() ? nullptr : parameters.c_str();
    open.nShow = SW_SHOWNORMAL;
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto launched = ShellExecuteExW(&open);
    const auto error = GetLastError();
    if (SUCCEEDED(com))
    {
        CoUninitialize();
    }
    auto process = win::Own(open.hProcess);
    if (!launched && error == ERROR_CANCELLED)
    {
        return Error(5, "ELEVATION_CANCELLED", "已取消以管理员身份启动游戏");
    }
    if (!launched || !process)
    {
        return Failure("ELEVATED_LAUNCH_FAILED", "无法以管理员身份启动游戏，请检查程序和系统权限", error);
    }
    const auto pid = GetProcessId(process.get());
    if (!pid)
    {
        return Error(5, "PROCESS_UNVERIFIED", "无法确认管理员游戏进程，请检查游戏是否已启动");
    }
    try
    {
        ProcessResult result;
        result.process = ProcessIdentity(pid, Created(process.get()));
        return result;
    }
    catch (const Error& failure)
    {
        return failure;
    }
}

bool ProcessMatches(ProcessIdentity identity)
{
    auto process =
        win::Own(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, identity.pid));
    if (!process)
    {
        return false;
    }
    try
    {
        return Created(process.get()) == identity.created && win::IsCurrentUser(process.get()) &&
               WaitForSingleObject(process.get(), 0) != WAIT_OBJECT_0;
    }
    catch (const Error&)
    {
        return false;
    }
}

Result<bool> StopProcess(ProcessIdentity identity)
{
    auto process = win::Own(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE,
                                        FALSE, identity.pid));
    if (!process)
    {
        return GetLastError() == ERROR_INVALID_PARAMETER
                   ? Result<bool>(false)
                   : Result<bool>(Error(5, "PROCESS_UNVERIFIED", "无法确认辅助进程身份"));
    }
    try
    {
        if (Created(process.get()) != identity.created)
        {
            return false;
        }
        if (!win::IsCurrentUser(process.get()))
        {
            return Error(5, "PROCESS_UNVERIFIED", "辅助进程用户已变化");
        }
        if (WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0)
        {
            return false;
        }
        if (!TerminateProcess(process.get(), 0))
        {
            return Error(5, "PROCESS_STOP_FAILED", "无法关闭本次启动的辅助进程");
        }
        WaitForSingleObject(process.get(), 5000);
        return true;
    }
    catch (const Error& error)
    {
        return error;
    }
}
} // namespace atri
