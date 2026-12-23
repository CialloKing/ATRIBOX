#include "platform/trace_pipe.hpp"

using namespace atri;
using namespace atri::win;

namespace
{
void Reply(HANDLE pipe, std::wstring_view message)
{
    trace::Send(pipe, message.data(), static_cast<DWORD>(message.size() * sizeof(wchar_t)));
}

void Monitor(HANDLE pipe, DWORD desktop)
{
    ULONG server = 0;
    DWORD session = 0;
    auto caller = Own(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, desktop));
    const auto expected = trace::Image(GetCurrentProcess()).parent_path() / "ATRIBOX.exe";
    if (!caller || !GetNamedPipeServerProcessId(pipe, &server) || server != desktop ||
        !ProcessIdToSessionId(desktop, &session) ||
        _wcsicmp(trace::Image(caller.get()).c_str(), expected.c_str()) != 0)
    {
        trace::Unavailable();
    }
    // UAC 可能由另一个管理员确认。核对游戏所属用户时，始终以发起请求的桌面为准。
    const auto owner = User(caller.get());
    const auto until = GetTickCount64() + monitorLimit + 30000;
    while (!trace::Pending(pipe))
    {
        if (GetTickCount64() >= until || WaitForSingleObject(caller.get(), 50) != WAIT_TIMEOUT)
        {
            return;
        }
    }
    trace::Games games{};
    DWORD bytes = 0;
    if (!ReadFile(pipe, games.data(), sizeof(games), &bytes, nullptr) || !bytes ||
        bytes % sizeof(trace::Identity))
    {
        trace::Unavailable();
    }
    const Targets targets;
    FileActivity activity{targets,
                          {},
                          [pipe]
                          {
                              Reply(pipe, L"ready");
                          }};
    activity.control = pipe;
    for (size_t i = 0; i < bytes / sizeof(trace::Identity); ++i)
    {
        const auto& game = games[i];
        auto process = Own(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, game.pid));
        DWORD current = 0;
        if (!process || !ProcessIdToSessionId(game.pid, &current) || current != session ||
            !EqualSid(Sid(owner), Sid(User(process.get()))))
        {
            trace::Unavailable();
        }
        const auto created = trace::Created(process.get());
        if (CompareFileTime(&game.created, &created) != 0)
        {
            trace::Unavailable();
        }
        activity.processes.emplace(game.pid, std::move(process));
    }
    activity.deadline = GetTickCount64() + monitorLimit;
    try
    {
        TraceWrites(activity);
    }
    catch (const Error& error)
    {
        Reply(pipe, error.code == "FILE_TRACE_DENIED" ? L"denied" : L"failed");
        return;
    }
    for (const auto& path : activity.paths)
    {
        Reply(pipe, path.native());
    }
    Reply(pipe, activity.incomplete ? L"partial" : L"done");
}
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR argument, int)
{
    try
    {
        SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
        wchar_t* end = nullptr;
        const auto pid = wcstoul(argument, &end, 10);
        if (!pid || *end)
        {
            return 2;
        }
        // 桌面是普通权限的管道服务端，禁止它模拟管理员令牌。
        auto pipe = Own(CreateFileW(trace::PipeName(pid).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                    OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr));
        DWORD mode = PIPE_READMODE_MESSAGE | PIPE_NOWAIT;
        if (!pipe || !SetNamedPipeHandleState(pipe.get(), &mode, nullptr, nullptr))
        {
            return 3;
        }
        Monitor(pipe.get(), pid);
        return 0;
    }
    catch (...)
    {
        return 1;
    }
}
