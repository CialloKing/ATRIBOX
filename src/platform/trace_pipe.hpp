#pragma once

#include "platform/file_monitor.hpp"

#include <array>

namespace atri::win::trace
{
// 一次授权只接受一组已核对的进程身份。管道不传游戏参数、数据库或可执行命令。
struct Identity
{
    DWORD pid;
    FILETIME created;
};
using Games = std::array<Identity, 64>;

inline std::wstring PipeName(DWORD desktop)
{
    return L"\\\\.\\pipe\\ATRIBOX.SaveMonitor." + std::to_wstring(desktop);
}

[[noreturn]] inline void Unavailable()
{
    throw Error(9, "FILE_TRACE_UNAVAILABLE", "无法连接存档监控程序，请检查安装或稍后重试");
}

inline std::filesystem::path Image(HANDLE process)
{
    std::wstring path(32768, L'\0');
    DWORD size = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &size))
    {
        Unavailable();
    }
    path.resize(size);
    return path;
}

inline FILETIME Created(HANDLE process)
{
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user))
    {
        Unavailable();
    }
    return created;
}

inline bool Pending(HANDLE pipe)
{
    DWORD available = 0;
    if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
    {
        Unavailable();
    }
    return available != 0;
}

inline void Send(HANDLE pipe, const void* data, DWORD bytes)
{
    // 消息管道在接收方无响应时不能无限期保留管理员进程。
    const auto until = GetTickCount64() + 5000;
    do
    {
        DWORD sent = 0;
        if (!WriteFile(pipe, data, bytes, &sent, nullptr))
        {
            Unavailable();
        }
        if (sent == bytes)
        {
            return;
        }
        Sleep(5);
    } while (GetTickCount64() < until);
    Unavailable();
}
} // namespace atri::win::trace
