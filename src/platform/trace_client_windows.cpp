#include "platform/trace_pipe.hpp"

#include <objbase.h>
#include <shellapi.h>

namespace atri::win
{
Handle RequestTrace()
{
    const auto desktop = trace::Image(GetCurrentProcess());
    const auto folder = desktop.parent_path();
    const auto helper = folder / "atribox-monitor.exe";
    // 只请求同目录中的实际程序，不跟随重定向到其他位置的文件链接。
    const auto attributes = GetFileAttributesW(helper.c_str());
    if (_wcsicmp(desktop.filename().c_str(), L"ATRIBOX.exe") != 0 || attributes == INVALID_FILE_ATTRIBUTES ||
        (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
    {
        trace::Unavailable();
    }
    // 每个桌面同时只申请一次。先占用本机管道，避免在手动监控期间重复提示。
    const auto pid = GetCurrentProcessId();
    auto pipe = Own(
        CreateNamedPipeW(trace::PipeName(pid).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                         PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
                         1, 4096, 128 * 1024, 0, nullptr));
    if (!pipe)
    {
        trace::Unavailable();
    }
    const auto argument = std::to_wstring(pid);
    SHELLEXECUTEINFOW open{};
    open.cbSize = sizeof(open);
    open.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    open.lpVerb = L"runas";
    open.lpFile = helper.c_str();
    open.lpDirectory = folder.c_str();
    open.lpParameters = argument.c_str();
    open.nShow = SW_HIDE;
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto launched = ShellExecuteExW(&open);
    const auto error = GetLastError();
    if (SUCCEEDED(com))
    {
        CoUninitialize();
    }
    auto process = Own(open.hProcess);
    if (!launched && (error == ERROR_CANCELLED || error == ERROR_ACCESS_DENIED))
    {
        throw Error(5, "FILE_TRACE_DENIED", "未授予存档监控管理员权限，可改用目录监听。");
    }
    if (!launched || !process)
    {
        trace::Unavailable();
    }
    const auto until = GetTickCount64() + 5000;
    while (!ConnectNamedPipe(pipe.get(), nullptr))
    {
        const auto status = GetLastError();
        if (status == ERROR_PIPE_CONNECTED)
        {
            break;
        }
        if (status != ERROR_PIPE_LISTENING || GetTickCount64() >= until ||
            WaitForSingleObject(process.get(), 10) != WAIT_TIMEOUT)
        {
            trace::Unavailable();
        }
    }
    ULONG client = 0;
    if (!GetNamedPipeClientProcessId(pipe.get(), &client) || !client || client != GetProcessId(process.get()))
    {
        trace::Unavailable();
    }
    return pipe;
}

void ReceiveWrites(HANDLE pipe, FileActivity& activity)
{
    trace::Games games{};
    const auto count = activity.processes.size();
    if (!count || count > games.size())
    {
        trace::Unavailable();
    }
    size_t index = 0;
    for (const auto& [pid, process] : activity.processes)
    {
        games[index++] = trace::Identity{pid, trace::Created(process.get())};
    }
    trace::Send(pipe, games.data(), static_cast<DWORD>(count * sizeof(trace::Identity)));
    auto until = GetTickCount64() + 15000;
    bool stopping = false;
    bool ready = false;
    std::wstring buffer(32768, L'\0');
    while (GetTickCount64() < until)
    {
        if (!stopping && activity.stop.stop_requested())
        {
            trace::Send(pipe, "!", 1);
            stopping = true;
            until = GetTickCount64() + 10000;
        }
        if (!trace::Pending(pipe))
        {
            Sleep(40);
            continue;
        }
        DWORD bytes = 0;
        if (!ReadFile(pipe, buffer.data(), static_cast<DWORD>(buffer.size() * sizeof(wchar_t)), &bytes,
                      nullptr) ||
            !bytes || bytes % sizeof(wchar_t))
        {
            trace::Unavailable();
        }
        const std::wstring_view message(buffer.data(), bytes / sizeof(wchar_t));
        if (message == L"denied")
        {
            throw Error(5, "FILE_TRACE_DENIED", "Windows 拒绝了文件跟踪权限，可改用目录监听。");
        }
        if (!ready && message == L"ready")
        {
            ready = true;
            if (!stopping)
            {
                until = GetTickCount64() + monitorLimit + 15000;
                activity.ready();
            }
        }
        else if (ready && (message == L"done" || message == L"partial"))
        {
            activity.incomplete = message == L"partial";
            return;
        }
        else if (ready && message.size() > 3 && message.substr(1, 2) == L":\\")
        {
            activity.Record(message);
        }
        else
        {
            trace::Unavailable();
        }
    }
    trace::Unavailable();
}
} // namespace atri::win
