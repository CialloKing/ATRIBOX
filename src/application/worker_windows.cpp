#include "application/save_internal.hpp"
#include "application/store.hpp"
#include "application/sync_internal.hpp"
#include "application/watch.hpp"
#include "application/worker.hpp"
#include "core/path.hpp"
#include "platform/process.hpp"
#include "platform/windows.hpp"

#include <netlistmgr.h>
#include <sddl.h>
#include <wrl/client.h>

#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <thread>

namespace atri
{
namespace
{
using namespace std::chrono_literals;
using namespace storage;
using namespace win;
using Json = nlohmann::json;
namespace fs = std::filesystem;
constexpr int protocol = 1;

template <class T> T Value(Result<T> result)
{
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    return std::get<T>(std::move(result));
}

struct Endpoint
{
    std::wstring name;
    std::wstring owner;
    std::string profile;
};

Endpoint Address(const fs::path& file, Database& db)
{
    const auto user = User(GetCurrentProcess());
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(Sid(user), &text))
    {
        throw Error(5, "IDENTITY_UNAVAILABLE", "无法取得当前用户标识");
    }
    std::unique_ptr<void, decltype(&LocalFree)> buffer(text, LocalFree);
    auto device = db.Prepare("SELECT id FROM current_device LIMIT 1");
    if (!device.Step())
    {
        throw Error(11, "INVALID_DATABASE", "缺少档案的设备信息");
    }
    const auto key = PathKey(fs::canonical(file));
    Endpoint result;
    result.owner = text;
    result.name =
        L"\\\\.\\pipe\\AtriBox-" + result.owner + L"-" + std::to_wstring(std::hash<std::string>()(key));
    result.profile = device.Text(0);
    return result;
}

Handle Listen(const Endpoint& address)
{
    auto acl = L"D:P(A;;GA;;;" + address.owner + L")";
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(acl.c_str(), SDDL_REVISION_1, &raw, nullptr))
    {
        throw Error(5, "IPC_DENIED", "无法创建本地通信权限");
    }
    std::unique_ptr<void, decltype(&LocalFree)> descriptor(raw, LocalFree);
    auto security = SECURITY_ATTRIBUTES();
    security.nLength = sizeof(security);
    security.lpSecurityDescriptor = raw;
    // 以第一条管道的独占所有权选出唯一监控者，拒绝来自网络的客户端。
    auto pipe = Own(
        CreateNamedPipeW(address.name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                         PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT | PIPE_REJECT_REMOTE_CLIENTS,
                         1, 4096, 4096, 500, &security));
    if (!pipe)
    {
        throw Error(13, "WORKER_BUSY", "该档案已有后台进程或无法创建本机管道", true);
    }
    return pipe;
}

bool Send(HANDLE pipe, const Json& value)
{
    const auto data = value.dump();
    DWORD sent = 0;
    return data.size() <= 1024 * 1024 &&
           WriteFile(pipe, data.data(), static_cast<DWORD>(data.size()), &sent, nullptr) &&
           sent == data.size();
}

Json Receive(HANDLE pipe, DWORD timeout)
{
    const auto until = GetTickCount64() + timeout;
    do
    {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr))
        {
            break;
        }
        if (available)
        {
            if (available > 1024 * 1024)
            {
                break;
            }
            std::vector<char> data(available);
            DWORD length = 0;
            if (!ReadFile(pipe, data.data(), static_cast<DWORD>(data.size()), &length, nullptr))
            {
                break;
            }
            return Json::parse(data.data(), data.data() + length, nullptr, false);
        }
        std::this_thread::sleep_for(5ms);
    } while (GetTickCount64() < until);
    return nullptr;
}

Json Envelope(const Endpoint& address)
{
    Json msg;
    msg["protocol"] = protocol;
    msg["profile"] = address.profile;
    return msg;
}

bool Compatible(const Json& msg, const Endpoint& address)
{
    return msg.is_object() && msg.contains("protocol") && msg.at("protocol") == protocol &&
           msg.contains("profile") && msg.at("profile") == address.profile;
}

std::optional<WorkerStatus> Exchange(const Endpoint& address, WorkerAction action, const Json& payload)
{
    const auto until = GetTickCount64() + 3000;
    auto pipe = Own(nullptr);
    while (!pipe)
    {
        pipe = Own(CreateFileW(address.name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                               SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
        if (pipe)
        {
            break;
        }
        const auto code = GetLastError();
        if (code == ERROR_FILE_NOT_FOUND)
        {
            return std::nullopt;
        }
        if (code != ERROR_PIPE_BUSY || GetTickCount64() >= until)
        {
            throw Error(13, "WORKER_BUSY", "无法连接后台，请稍后重试", true);
        }
        WaitNamedPipeW(address.name.c_str(), 100);
    }
    ULONG pid = 0;
    if (!GetNamedPipeServerProcessId(pipe.get(), &pid))
    {
        throw Error(5, "IPC_DENIED", "无法验证本地后台进程");
    }
    auto server = Own(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!server || !IsCurrentUser(server.get()))
    {
        throw Error(5, "IPC_DENIED", "后台进程属于不同用户");
    }
    auto request = Envelope(address);
    request["action"] = static_cast<int>(action);
    if (action == WorkerAction::Register)
    {
        request["payload"] = payload;
    }
    const auto reply = Send(pipe.get(), request) ? Receive(pipe.get(), 5000) : Json(nullptr);
    if (!Compatible(reply, address) || !reply.contains("active") || !reply.contains("persistent"))
    {
        throw Error(11, "IPC_INVALID_REPLY", "后台回执缺失或协议不一致，请先检查后台状态");
    }
    return WorkerStatus(pid, reply.at("active").get<std::size_t>(), reply.at("persistent").get<bool>());
}

Handle Spawn(const fs::path& file, bool temporary)
{
    std::wstring path(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (size == 0 || size >= path.size())
    {
        throw Error(9, "WORKER_NOT_FOUND", "无法确定后台程序所在目录");
    }
    const auto binary = fs::path(path.substr(0, size)).parent_path() / "atriboxd.exe";
    auto command = L"\"" + binary.wstring() + L"\" --data-dir \"" +
                   fs::canonical(file).parent_path().wstring() + L"\\.\"";
    if (temporary)
    {
        command += L" --until-idle";
    }
    auto startup = STARTUPINFOW();
    startup.cb = sizeof(startup);
    auto process = PROCESS_INFORMATION();
    if (!CreateProcessW(binary.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        nullptr, &startup, &process))
    {
        throw Error(9, "WORKER_START_FAILED", "无法启动同目录的 atriboxd.exe");
    }
    auto thread = Own(process.hThread);
    return Own(process.hProcess);
}

void WatchTransfers(std::stop_token stop, const fs::path& file)
{
    // 网络操作不能占用计时和管道线程。这里使用普通可见范围，不能继承监控隐私作品的权限。
    struct Apartment
    {
        HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~Apartment()
        {
            if (SUCCEEDED(status))
            {
                CoUninitialize();
            }
        }
    } apartment;
    Microsoft::WRL::ComPtr<INetworkListManager> network;
    CoCreateInstance(__uuidof(NetworkListManager), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&network));
    bool offline = false;
    const Sync service(file);
    SyncRequest request;
    request.confirmed = true;
    while (!stop.stop_requested())
    {
        try
        {
            auto db = OpenLibrary(file, Access::Write);
            while (!stop.stop_requested())
            {
                VARIANT_BOOL online = VARIANT_FALSE;
                if (network && SUCCEEDED(network->get_IsConnectedToInternet(&online)))
                {
                    if (offline && online)
                    {
                        db.Execute("UPDATE transfers SET retry_after=unixepoch() WHERE automatic=1 AND "
                                   "attempts>0 AND retry_after>unixepoch();"
                                   "UPDATE sync_events SET retry_after=unixepoch() WHERE attempts>0 AND "
                                   "retry_after>unixepoch();");
                    }
                    offline = !online;
                }
                for (const auto& item : sync::DueEvents(db))
                {
                    if (stop.stop_requested())
                    {
                        return;
                    }
                    sync::CompleteEvent(db, item, service.Run(item));
                }
                for (const auto& item : sync::DueRetries(db, {}, request, true))
                {
                    if (stop.stop_requested())
                    {
                        return;
                    }
                    // 每一项独立持久化成功或退避状态，单个目标失败不阻断后续目标。
                    service.Run(item);
                }
                for (int i = 0; i < 10 && !stop.stop_requested(); ++i)
                {
                    std::this_thread::sleep_for(200ms);
                }
            }
        }
        catch (const Error&)
        {
            std::this_thread::sleep_for(1s);
        }
        catch (const fs::filesystem_error&)
        {
            std::this_thread::sleep_for(1s);
        }
        catch (const Json::exception&)
        {
            std::this_thread::sleep_for(1s);
        }
    }
}

class Monitor
{
  public:
    Monitor(const fs::path& file, Database& db, bool keep)
        : time_(file), db_(db), expires_(keep ? 0 : AwakeMilliseconds() + 60000), persistent(keep)
    {
    }
    void Sample(bool flush = false)
    {
        std::int64_t version = 0;
        {
            auto check = db_.Prepare("PRAGMA data_version");
            check.Step();
            version = check.Number(0);
        }
        if (version != version_)
        {
            targets_ = Value(time_.Programs());
            hidden_.clear();
            auto hidden =
                db_.Prepare("SELECT id FROM editions WHERE game_id IN (SELECT id FROM games WHERE hidden=1)");
            while (hidden.Step())
            {
                hidden_.insert(hidden.Text(0));
            }
        }
        std::set<std::string> installations;
        const auto running = Value(RunningPrograms(targets_, false, &installations));
        const auto now = AwakeMilliseconds();
        ActiveInstallations activeByEdition;
        if (!installations.empty())
        {
            for (const auto& target : targets_)
            {
                if (installations.contains(target.installation_id))
                {
                    auto [it, first] = activeByEdition.emplace(target.edition_id, target.installation_id);
                    if (!first && it->second != target.installation_id)
                    {
                        it->second.clear();
                    }
                }
            }
        }
        Value(time_.Sample(running, now, flush || installations != installations_, activeByEdition));
        if (version != version_ || installations != installations_)
        {
            for (const auto& id : installations_)
            {
                if (!installations.contains(id))
                {
                    Finish(id);
                }
            }
            for (const auto& id : installations)
            {
                if (!installations_.contains(id))
                {
                    auto clear = db_.Prepare(
                        "UPDATE installations SET launch_requested=0 WHERE id=? AND launch_requested<>0");
                    clear.Bind(1, id);
                    clear.Step();
                }
            }
            ObserveSaves(db_, installations);
            installations_ = std::move(installations);
            version_ = version;
        }
        active = running.size();
        visible_ = 0;
        for (const auto& group : running)
        {
            visible_ += !hidden_.contains(group.first);
        }
        if (active)
        {
            expires_ = now + 5000;
        }
    }
    void Request(HANDLE pipe, const Endpoint& address)
    {
        if (!ConnectNamedPipe(pipe, nullptr))
        {
            const auto reason = GetLastError();
            if (reason == ERROR_NO_DATA)
            {
                // 客户端可能在写入请求前退出，释放实例供下一次连接使用。
                DisconnectNamedPipe(pipe);
            }
            if (reason != ERROR_PIPE_CONNECTED)
            {
                return;
            }
        }
        const auto msg = Receive(pipe, 300);
        if (Compatible(msg, address) && msg.contains("action") && msg.at("action").is_number_integer())
        {
            const auto& action = msg.at("action");
            if (action == static_cast<int>(WorkerAction::Stop))
            {
                Value(time_.Sample(ProcessGroups(), AwakeMilliseconds(), true));
                active = 0;
                stopped = true;
            }
            else if (action == static_cast<int>(WorkerAction::Start))
            {
                persistent = true;
            }
            else if (action == static_cast<int>(WorkerAction::UntilIdle))
            {
                // 取消常驻时保留运行中的游戏、启动器交接期和待处理的退出存档。
                Sample();
                persistent = false;
            }
            else if (action == static_cast<int>(WorkerAction::Ensure))
            {
                expires_ = AwakeMilliseconds() + 60000;
                Sample();
            }
            else if (action == static_cast<int>(WorkerAction::Checkpoint))
            {
                Sample(true);
            }
            else if (action == static_cast<int>(WorkerAction::Register))
            {
                if (!msg.contains("payload") || !Register(msg.at("payload")))
                {
                    DisconnectNamedPipe(pipe);
                    return;
                }
                Sample(true);
            }
            else if (action != static_cast<int>(WorkerAction::Status))
            {
                DisconnectNamedPipe(pipe);
                return;
            }
            auto reply = Envelope(address);
            reply["active"] = stopped ? 0 : visible_;
            reply["persistent"] = persistent;
            if (Send(pipe, reply))
            {
                // 不无限等待失联客户端读取回执。客户端读完后即关闭连接。
                Receive(pipe, 250);
            }
        }
        DisconnectNamedPipe(pipe);
    }
    bool Live() const
    {
        if (stopped || persistent || active || AwakeMilliseconds() < expires_)
        {
            return !stopped;
        }
        return db_
            .Prepare("SELECT 1 FROM save_rules WHERE activity='pending' AND installation_id IN (SELECT id "
                     "FROM local_installations) LIMIT 1")
            .Step();
    }
    bool Persistent() const
    {
        return persistent;
    }

  private:
    struct Cleanup
    {
        std::vector<ProcessIdentity> auxiliaries;
        Json actions;
    };

    void Finish(const std::string& installation)
    {
        const auto found = cleanup_.find(installation);
        if (found == cleanup_.end())
        {
            return;
        }
        for (const auto process : found->second.auxiliaries)
        {
            StopProcess(process);
        }
        for (const auto& action : found->second.actions)
        {
            if (action.at("phase") != "exit")
            {
                continue;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(action.at("delay_ms").get<int>()));
            const auto result = StartProcess(FromUtf8(action.at("program").get<std::string>()),
                                             action.at("arguments").get<std::vector<std::string>>(), {}, {},
                                             action.at("wait").get<bool>());
            if (std::holds_alternative<Error>(result) && action.at("on_failure") == "abort")
            {
                break;
            }
            if (const auto* started = std::get_if<ProcessResult>(&result); started && started->exit_code &&
                                                                           *started->exit_code != 0 &&
                                                                           action.at("on_failure") == "abort")
            {
                break;
            }
        }
        cleanup_.erase(found);
    }

    bool Register(const Json& payload)
    {
        if (!payload.is_object() || !payload.contains("installation") ||
            !payload.at("installation").is_string() || !payload.contains("auxiliaries") ||
            !payload.at("auxiliaries").is_array() || !payload.contains("actions") ||
            !payload.at("actions").is_array())
        {
            return false;
        }
        const auto installation = payload.at("installation").get<std::string>();
        Cleanup cleanup;
        cleanup.actions = payload.at("actions");
        for (const auto& item : payload.at("auxiliaries"))
        {
            if (!item.is_object() || !item.contains("pid") || !item.contains("created") ||
                !item.at("pid").is_number_unsigned() || !item.at("created").is_number_unsigned())
            {
                return false;
            }
            const ProcessIdentity identity(item.at("pid").get<std::uint32_t>(),
                                           item.at("created").get<std::uint64_t>());
            if (!ProcessMatches(identity))
            {
                return false;
            }
            cleanup.auxiliaries.push_back(identity);
        }
        if (!cleanup.actions.is_array() || cleanup.actions.size() > 32)
        {
            return false;
        }
        for (const auto& action : cleanup.actions)
        {
            if (!action.is_object() || !action.contains("phase") || !action.contains("program") ||
                !action.contains("arguments") || !action.contains("delay_ms") || !action.contains("wait") ||
                !action.contains("on_failure") ||
                (action.at("phase") != "before" && action.at("phase") != "after" &&
                 action.at("phase") != "exit"))
            {
                return false;
            }
        }
        if (cleanup_.contains(installation))
        {
            return false;
        }
        cleanup_.emplace(installation, std::move(cleanup));
        if (!installations_.contains(installation))
        {
            Finish(installation);
        }
        return true;
    }

    Playtime time_;
    Database& db_;
    Targets targets_;
    std::set<std::string> installations_;
    std::int64_t version_ = -1;
    std::int64_t expires_;
    bool persistent;
    bool stopped = false;
    std::size_t active = 0;
    std::size_t visible_ = 0;
    std::set<std::string> hidden_;
    std::map<std::string, Cleanup> cleanup_;
};
} // namespace

Result<WorkerStatus> ControlWorker(const fs::path& file, WorkerAction action, const Json& payload)
{
    try
    {
        CheckLocalDatabase(file);
        const bool launch = action == WorkerAction::Start || action == WorkerAction::Ensure;
        if (!launch && !fs::exists(file))
        {
            return WorkerStatus();
        }
        auto db = OpenLibrary(file, launch ? Access::Create : Access::Read);
        const auto address = Address(file, db);
        if (const auto result = Exchange(address, action, payload))
        {
            return *result;
        }
        if (!launch)
        {
            return WorkerStatus();
        }
        auto child = Spawn(file, action == WorkerAction::Ensure);
        const auto until = GetTickCount64() + 5000;
        while (GetTickCount64() < until)
        {
            const auto exited = WaitForSingleObject(child.get(), 30) == WAIT_OBJECT_0;
            if (const auto result = Exchange(address, action, payload))
            {
                return *result;
            }
            if (exited)
            {
                break;
            }
        }
        return Error(15, "WORKER_START_FAILED", "后台未就绪，请查看后台诊断", true);
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const Json::exception&)
    {
        return Error(11, "IPC_INVALID_REPLY", "无法读取后台回执");
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "FILE_ACCESS_FAILED", "无法访问本地档案");
    }
}

Result<bool> RunWorker(const fs::path& file, bool persistent)
{
    try
    {
        CheckLocalDatabase(file);
        storage::LocalProcessing local(file);
        auto db = OpenLibrary(file, Access::Create);
        save::ScopeLock identity(file, "device.worker");
        const auto address = Address(file, db);
        auto pipe = Listen(address);
        std::jthread discovery(WatchFolders, Library(file));
        Monitor monitor(file, db, persistent);
        monitor.Sample();
        std::jthread saves(WatchSaves, file);
        std::jthread transfers;
        auto next = AwakeMilliseconds() + 400;
        while (monitor.Live())
        {
            if (monitor.Persistent() && !transfers.joinable())
            {
                transfers = std::jthread(WatchTransfers, file);
            }
            if (AwakeMilliseconds() >= next)
            {
                monitor.Sample();
                next = AwakeMilliseconds() + 400;
            }
            monitor.Request(pipe.get(), address);
            std::this_thread::sleep_for(40ms);
        }
        return true;
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "FILE_ACCESS_FAILED", "无法访问后台档案");
    }
}
} // namespace atri
