#include "platform/process.hpp"

#include "application/store.hpp"
#include "core/path.hpp"
#include "platform/windows.hpp"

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
            auto process =
                win::Own(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID));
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
} // namespace atri
