#include "runtime.hpp"

#include "application/tasks.hpp"
#include "core/path.hpp"
#include "sync/repository.hpp"

#ifdef _WIN32
#include "platform/windows.hpp"
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace atri::cli
{
namespace
{
[[noreturn]] void Failed()
{
    throw Error(9, "TASK_START_FAILED", "后台任务启动失败，请查看任务列表并恢复");
}
} // namespace

void Runtime::Start(const std::string& id) const
{
    const auto dir = std::filesystem::canonical(library.File()).parent_path();
    if (!sync::Identifier(id))
    {
        Failed();
    }
    // 只向同一个程序传递档案和任务 ID。凭据不出现在命令行或任务记录。
#ifdef _WIN32
    std::wstring exe(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (!length || length >= exe.size())
    {
        Failed();
    }
    exe.resize(length);
    auto cmd =
        L"\"" + exe + L"\" --data-dir \"" + dir.wstring() + L"\\.\" task work --id " + FromUtf8(id).wstring();
    auto startup = STARTUPINFOW();
    startup.cb = sizeof(startup);
    auto process = PROCESS_INFORMATION();
    if (!token.empty() && !SetEnvironmentVariableW(L"ATRIBOX_AGENT_TOKEN", FromUtf8(token).c_str()))
    {
        Failed();
    }
    const auto created = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &startup, &process);
    SetEnvironmentVariableW(L"ATRIBOX_AGENT_TOKEN", nullptr);
    if (!created)
    {
        Failed();
    }
    auto thread = win::Own(process.hThread);
    auto child = win::Own(process.hProcess);
#else
    // macOS 没有 /proc，先取当前 CLI 的实际路径，避免从 PATH 启动另一个版本。
#ifdef __APPLE__
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string exe(size, '\0');
    if (!size || _NSGetExecutablePath(exe.data(), &size) != 0)
    {
        Failed();
    }
    const auto* executable = exe.c_str();
#else
    const auto* executable = "/proc/self/exe";
#endif
    const auto pid = fork();
    if (pid == 0)
    {
        if (setsid() < 0)
        {
            _exit(1);
        }
        const auto child = fork();
        if (child != 0)
        {
            _exit(child < 0 ? 1 : 0);
        }
        const auto fd = open("/dev/null", O_RDWR);
        if (fd < 0 || dup2(fd, 0) < 0 || dup2(fd, 1) < 0 || dup2(fd, 2) < 0 ||
            (!token.empty() && setenv("ATRIBOX_AGENT_TOKEN", token.c_str(), 1)))
        {
            _exit(1);
        }
        if (fd > 2)
        {
            close(fd);
        }
        execl(executable, "atribox-cli", "--data-dir", dir.c_str(), "task", "work", "--id", id.c_str(),
              static_cast<char*>(nullptr));
        _exit(1);
    }
    int status = 0;
    if (pid < 0 || waitpid(pid, &status, 0) != pid || !WIFEXITED(status) || WEXITSTATUS(status))
    {
        Failed();
    }
#endif
}
} // namespace atri::cli
