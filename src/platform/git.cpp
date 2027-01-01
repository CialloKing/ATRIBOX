#include "platform/git.hpp"

#include "core/path.hpp"
#include "core/result.hpp"
#include "platform/portable.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <thread>

#ifdef _WIN32
#include "platform/windows.hpp"
#include <fcntl.h>
#include <io.h>
#else
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace atri
{
namespace
{
[[noreturn]] void Unavailable()
{
    throw Error(3, "GIT_UNAVAILABLE", "未能启动系统 Git，请检查安装和 PATH");
}

[[noreturn]] void IOFailure()
{
    throw Error(9, "GIT_IO_FAILED", "无法读写 Git 临时数据，请核对磁盘空间和权限");
}

using Stream = std::unique_ptr<FILE, int (*)(FILE*)>;

Stream Temporary([[maybe_unused]] const std::filesystem::path& directory)
{
    // stdin/stdout 分离，避免大对象同时写满两个管道。句柄关闭时由系统清除。
#ifdef _WIN32
    std::error_code error;
    const auto folder = directory.empty() ? std::filesystem::temp_directory_path(error) : directory;
    GUID id;
    wchar_t name[40];
    if (error || FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, std::size(name)))
    {
        IOFailure();
    }
    const auto path = folder / (std::wstring(L"atb-") + name + L".tmp");
    auto security = SECURITY_ATTRIBUTES();
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    // 一次创建并设置关闭后删除，避免进程在占位和重新打开之间退出而残留空文件。
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, &security, CREATE_NEW,
                              FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        IOFailure();
    }
    const auto fd = _open_osfhandle(reinterpret_cast<intptr_t>(file), _O_RDWR | _O_BINARY);
    if (fd < 0)
    {
        CloseHandle(file);
        IOFailure();
    }
    Stream stream(_fdopen(fd, "w+b"), std::fclose);
    if (!stream)
    {
        _close(fd);
        IOFailure();
    }
#else
    Stream stream(std::tmpfile(), std::fclose);
    if (!stream)
    {
        IOFailure();
    }
#endif
    return stream;
}

std::string Read(FILE* file)
{
    if (std::fseek(file, 0, SEEK_END) != 0)
    {
        IOFailure();
    }
    const auto n = std::ftell(file);
    if (n < 0 || n > 64 * 1024 * 1024)
    {
        throw Error(11, "GIT_OUTPUT_LIMIT", "Git 单次输出超过 64 MiB");
    }
    std::rewind(file);
    std::string bytes(static_cast<std::size_t>(n), '\0');
    if (std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size())
    {
        IOFailure();
    }
    return bytes;
}

#ifdef _WIN32
std::wstring Quote(const std::string& value)
{
    std::wstring result = L" \"";
    std::size_t slashes = 0;
    for (const auto c : FromUtf8(value).wstring())
    {
        if (c == L'\\')
        {
            ++slashes;
            continue;
        }
        result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        result += c;
        slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}

std::filesystem::path FindExecutable(const wchar_t* name)
{
    std::wstring paths(32768, L'\0'), binary(paths);
    const auto length = GetEnvironmentVariableW(L"PATH", paths.data(), static_cast<DWORD>(paths.size()));
    if (!length || length >= paths.size())
    {
        return {};
    }
    const auto found =
        SearchPathW(paths.c_str(), name, nullptr, static_cast<DWORD>(binary.size()), binary.data(), nullptr);
    if (!found || found >= binary.size())
    {
        return {};
    }
    binary.resize(found);
    return binary;
}

int Execute(const std::vector<std::string>& args, FILE* in, FILE* out, FILE* err,
            const std::string& httpsProxy, bool tracePackets, const std::filesystem::path& temp)
{
    const auto binary = FindExecutable(L"git.exe");
    if (binary.empty())
    {
        Unavailable();
    }
    std::wstring command = L"git.exe";
    for (const auto& arg : args)
    {
        command += Quote(arg);
    }
    auto env = std::unique_ptr<wchar_t, decltype(&FreeEnvironmentStringsW)>(GetEnvironmentStringsW(),
                                                                            FreeEnvironmentStringsW);
    if (!env)
    {
        Unavailable();
    }
    std::wstring block;
    // 启动方可能本身就在源码仓库的 Git 钩子内，绝不继承其对象目录、索引和引用。
    for (auto* p = env.get(); *p; p += wcslen(p) + 1)
    {
        if (!temp.empty() &&
            (!_wcsnicmp(p, L"TEMP=", 5) || !_wcsnicmp(p, L"TMP=", 4) || !_wcsnicmp(p, L"TMPDIR=", 7)))
        {
            continue;
        }
        if (_wcsnicmp(p, L"GIT_", 4) && _wcsnicmp(p, L"ATRIBOX_", 8) && _wcsnicmp(p, L"LC_ALL=", 7) &&
            _wcsnicmp(p, L"GCM_INTERACTIVE=", 16) &&
            (httpsProxy.empty() || _wcsnicmp(p, L"HTTPS_PROXY=", 12)))
        {
            block.append(p, wcslen(p) + 1);
        }
    }
    if (!temp.empty())
    {
        // 只改变 Git 及其辅助进程的临时目录，游戏仍继承原来的系统环境。
        for (const auto* key : {L"TEMP=", L"TMP=", L"TMPDIR="})
        {
            block += key;
            block += temp.native();
            block.push_back(L'\0');
        }
    }
    // 只给当前目标的联网子进程传代理，不修改全局配置，也不把代理信息写进命令行。
    if (!httpsProxy.empty())
    {
        block += L"HTTPS_PROXY=";
        block += FromUtf8(httpsProxy).native();
        block.push_back(L'\0');
    }
    if (tracePackets)
    {
        block += L"GIT_TRACE_PACKET=1";
        block.push_back(L'\0');
    }
    constexpr wchar_t extra[] = L"GIT_TERMINAL_PROMPT=0\0GCM_INTERACTIVE=never\0LC_ALL=C\0";
    block.append(extra, std::size(extra));
    auto handle = [](FILE* f)
    {
        return reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(f)));
    };
    auto startup = STARTUPINFOEXW();
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    HANDLE handles[3];
    handles[0] = startup.StartupInfo.hStdInput = handle(in);
    handles[1] = startup.StartupInfo.hStdOutput = handle(out);
    handles[2] = startup.StartupInfo.hStdError = handle(err);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    auto* list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size))
    {
        Unavailable();
    }
    std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)> owner(
        list, DeleteProcThreadAttributeList);
    startup.lpAttributeList = list;
    auto process = PROCESS_INFORMATION();
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles),
                                   nullptr, nullptr) ||
        !CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                        block.data(), nullptr, &startup.StartupInfo, &process))
    {
        Unavailable();
    }
    auto thread = win::Own(process.hThread);
    auto child = win::Own(process.hProcess);
    DWORD result = 0;
    if (WaitForSingleObject(child.get(), 90000) != WAIT_OBJECT_0 || !GetExitCodeProcess(child.get(), &result))
    {
        TerminateProcess(child.get(), 15);
        return -1;
    }
    return static_cast<int>(result);
}
#else
int Execute(const std::vector<std::string>& args, FILE* in, FILE* out, FILE* err, const std::string&,
            bool tracePackets, const std::filesystem::path&)
{
    std::vector<char*> argv, env;
    argv.push_back(const_cast<char*>("git"));
    for (const auto& arg : args)
    {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);
    for (auto** p = environ; *p; ++p)
    {
        const std::string_view value(*p);
        if (!value.starts_with("GIT_") && !value.starts_with("ATRIBOX_") && !value.starts_with("LC_ALL=") &&
            !value.starts_with("GCM_INTERACTIVE="))
        {
            env.push_back(*p);
        }
    }
    env.push_back(const_cast<char*>("LC_ALL=C"));
    env.push_back(const_cast<char*>("GIT_TERMINAL_PROMPT=0"));
    env.push_back(const_cast<char*>("GCM_INTERACTIVE=never"));
    if (tracePackets)
    {
        env.push_back(const_cast<char*>("GIT_TRACE_PACKET=1"));
    }
    env.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions))
    {
        Unavailable();
    }
    pid_t child = 0;
    const int rc = posix_spawn_file_actions_adddup2(&actions, fileno(in), 0) ||
                   posix_spawn_file_actions_adddup2(&actions, fileno(out), 1) ||
                   posix_spawn_file_actions_adddup2(&actions, fileno(err), 2) ||
                   posix_spawnp(&child, "git", &actions, nullptr, argv.data(), env.data());
    posix_spawn_file_actions_destroy(&actions);
    if (rc)
    {
        Unavailable();
    }
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    for (;;)
    {
        const auto result = waitpid(child, &status, WNOHANG);
        if (result == child)
        {
            return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
        }
        if (result < 0 && errno != EINTR)
        {
            Unavailable();
        }
        if (std::chrono::steady_clock::now() > deadline)
        {
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            return -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

std::filesystem::path FindExecutable(const char* name)
{
    const auto* value = std::getenv("PATH");
    std::string_view paths = value ? value : "";
    for (;;)
    {
        const auto end = paths.find(':');
        const auto path = std::filesystem::path(paths.substr(0, end)) / name;
        std::error_code ec;
        if (std::filesystem::is_regular_file(path, ec) && ::access(path.c_str(), X_OK) == 0)
        {
            return std::filesystem::absolute(path, ec);
        }
        if (end == paths.npos)
        {
            return {};
        }
        paths.remove_prefix(end + 1);
    }
}
#endif

// 空仓库没有引用可用于判断对象格式。只读入站协商包，丢弃跟踪行，避免引用名影响错误分类。
void ReadObjectFormat(std::string& diagnostic, std::string& format)
{
    std::string errors;
    format.clear();
    for (std::string_view rest = diagnostic; !rest.empty();)
    {
        const auto end = rest.find('\n');
        const auto line = rest.substr(0, end);
        rest.remove_prefix(end == rest.npos ? rest.size() : end + 1);
        const auto packet = line.find("packet: ");
        if (packet == line.npos)
        {
            errors.append(line).push_back('\n');
            continue;
        }
        const auto incoming = line.find("< ", packet);
        if (incoming == line.npos)
        {
            continue;
        }
        // v2 每行一项能力，v0/v1 在首个引用或 capabilities^{} 后附带能力列表。
        const auto data = line.substr(incoming + 2);
        const auto key = data.find("object-format=");
        if (key == 0 || (key != data.npos && data[key - 1] == ' ' && data.find("\\0") < key))
        {
            const auto value = data.substr(key + std::string_view("object-format=").size());
            format = value.substr(0, value.find_first_of(" \r\t"));
        }
    }
    diagnostic = std::move(errors);
}
} // namespace

bool GitAvailable()
{
    // 本地诊断只检查搜索路径，不执行 PATH 中的程序。
#ifdef _WIN32
    return !FindExecutable(L"git.exe").empty();
#else
    return !FindExecutable("git").empty();
#endif
}

std::string GitHubHelper()
{
#ifdef _WIN32
    const auto binary = FindExecutable(L"gh.exe");
#else
    const auto binary = FindExecutable("gh");
#endif
    if (binary.empty())
    {
        return {};
    }
    // Git 在各平台都用 sh 解释 helper。固定已找到的程序，路径和仓库参数不能成为脚本。
    std::string helper = "!'";
    for (const auto c : binary.generic_u8string())
    {
        if (c == '\'')
        {
            helper += "'\\''";
        }
        else
        {
            helper += static_cast<char>(c);
        }
    }
    return helper + "' auth git-credential";
}

GitReply RunGit(const std::vector<std::string>& arguments, std::string_view input,
                const std::string& httpsProxy, std::string* objectFormat)
{
    const auto directory = PortableTempDirectory();
    if (const auto* error = std::get_if<Error>(&directory))
    {
        throw *error;
    }
    const auto& temp = std::get<std::filesystem::path>(directory);
    auto in = Temporary(temp), out = Temporary(temp), err = Temporary(temp);
    if ((!input.empty() && std::fwrite(input.data(), 1, input.size(), in.get()) != input.size()) ||
        std::fseek(in.get(), 0, SEEK_SET))
    {
        IOFailure();
    }
    const auto result =
        Execute(arguments, in.get(), out.get(), err.get(), httpsProxy, objectFormat != nullptr, temp);
    auto diagnostic = Read(err.get());
    if (objectFormat)
    {
        ReadObjectFormat(diagnostic, *objectFormat);
    }
    return GitReply(result, Read(out.get()), std::move(diagnostic));
}
} // namespace atri
