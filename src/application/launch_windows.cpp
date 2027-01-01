#include "application/launch.hpp"
#include "application/presets.hpp"
#include "application/save_internal.hpp"
#include "application/steam_manifest.hpp"
#include "application/store.hpp"
#include "application/worker.hpp"

#include "core/content.hpp"
#include "core/path.hpp"
#include "platform/process.hpp"

#include <algorithm>
#include <chrono>
#include <memory>
#include <thread>
#include <windows.h>

#include <shellapi.h>

namespace atri
{
namespace
{
namespace fs = std::filesystem;

Result<LaunchInfo> Prepare(const Game& game, const std::string& installationId)
{
    std::optional<LaunchInfo> plan;
    for (const auto& edition : game.editions)
    {
        for (const auto& installed : edition.installations)
        {
            if (!installationId.empty() && installed.id != installationId)
            {
                continue;
            }
            if (plan)
            {
                return Error(4, "AMBIGUOUS_INSTALLATION", "有多个安装实例，请明确选择要启动的程序");
            }
            plan.emplace(
                LaunchInfo{game.id, game.revision, edition.name, installed, "", "", "", "", std::nullopt});
        }
    }
    if (!plan)
    {
        return Error(3, "INSTALLATION_NOT_FOUND", "找不到此作品的安装实例，请先关联本机程序");
    }

    const auto path = FromUtf8(plan->installation.executable);
    const auto& name = path.native();
    // 直接启动只接受已登记的本机 EXE，不解析文件关联、网络路径或替代数据流。
    if (!path.is_absolute() || name.starts_with(L"\\\\") || name.find(L':', 2) != std::wstring::npos ||
        name.find(L'"') != std::wstring::npos || _wcsicmp(path.extension().c_str(), L".exe") != 0 ||
        GetDriveTypeW(path.root_path().c_str()) == DRIVE_REMOTE)
    {
        return Error(11, "UNSUPPORTED_EXECUTABLE", "仅支持直接启动本机的 .exe 程序");
    }
    if (!fs::is_regular_file(path))
    {
        steam::CheckInstalled(path, plan->installation.steam_app_id);
        return Error(3, "EXECUTABLE_NOT_FOUND", "找不到已登记的游戏程序，请检查路径和磁盘");
    }
    if (fs::canonical(path) != path)
    {
        return Error(7, "EXECUTABLE_CHANGED", "程序路径已重定向，请重新检查安装实例");
    }
    if (!plan->installation.steam_app_id.empty() &&
        !ValidExternalId("steam", plan->installation.steam_app_id))
    {
        return Error(11, "INVALID_STEAM_APP", "无效的 Steam AppID");
    }
    plan->working_directory = Utf8(path.parent_path());
    return std::move(*plan);
}

RunState Inspect(Database& db, const std::string& installation, bool activate)
{
    const auto targets = storage::ReadPrograms(db, storage::RequireText(installation));
    if (targets.empty())
    {
        throw Error(3, "INSTALLATION_NOT_FOUND", "找不到安装实例");
    }
    const auto result = RunningPrograms(targets);
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    const auto& groups = std::get<ProcessGroups>(result);
    if (!groups.empty())
    {
        if (activate && !ActivateGameWindow(groups.begin()->second))
        {
            throw Error(10, "GAME_WINDOW_UNAVAILABLE", "游戏正在运行，未找到可切换的窗口或系统拒绝切换");
        }
        return RunState::Running;
    }
    auto pending = db.Prepare(
        "SELECT 1 FROM installations WHERE id=? AND unixepoch()-launch_requested BETWEEN 0 AND 59");
    pending.Bind(1, installation);
    return pending.Step() ? RunState::Starting : RunState::Idle;
}

// 只有经 Steam 或启动器交接才需要跨进程保留等待期。直接启动由进程身份判断退出。
void Handoff(Database& db, const std::string& installation, bool pending)
{
    auto update = db.Prepare(
        "UPDATE installations SET launch_requested=CASE WHEN ?1 THEN unixepoch() ELSE 0 END WHERE id=?2");
    update.Bind(1, pending);
    update.Bind(2, installation);
    update.Step();
}

std::vector<ProcessIdentity> Actions(const nlohmann::json& actions, std::string_view phase)
{
    std::vector<ProcessIdentity> children;
    for (const auto& action : actions)
    {
        if (action.at("phase").get<std::string>() != phase)
        {
            continue;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(action.at("delay_ms").get<int>()));
        const auto process = StartProcess(FromUtf8(action.at("program").get<std::string>()),
                                          action.at("arguments").get<std::vector<std::string>>(), {}, {},
                                          action.at("wait").get<bool>());
        if (const auto* error = std::get_if<Error>(&process))
        {
            if (action.at("on_failure") == "abort")
            {
                for (const auto child : children)
                {
                    StopProcess(child);
                }
                throw *error;
            }
            continue;
        }
        const auto& started = std::get<ProcessResult>(process);
        if (started.exit_code && *started.exit_code != 0)
        {
            if (action.at("on_failure") == "abort")
            {
                for (const auto child : children)
                {
                    StopProcess(child);
                }
                throw Error(1, "ACTION_FAILED", "辅助程序返回非零状态，已停止后续动作");
            }
            continue;
        }
        if (!started.exit_code && action.at("close_on_exit").get<bool>())
        {
            children.push_back(started.process);
        }
    }
    return children;
}
} // namespace

Result<RunState> GameState(const Library& library, const std::string& installation, bool activate)
{
    return storage::Invoke(library.File(), Access::Read,
                           [&](Database& db)
                           {
                               return Inspect(db, installation, activate);
                           });
}

Result<LaunchInfo> Launch(const Library& library, const std::string& id, const LaunchRequest& request)
{
    // 确认后按作品、安装实例和修订重新解析。调用者不能用自填路径替代预览中的程序。
    if (!request.preview &&
        (!request.confirmed || !request.expected_revision || request.installation_id.empty()))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请预览并确认安装实例和作品修订后再启动");
    }
    auto current = library.Show(id, request.expected_revision);
    if (const auto* error = std::get_if<Error>(&current))
    {
        return *error;
    }
    try
    {
        auto result = Prepare(std::get<Game>(current), request.installation_id);
        if (std::holds_alternative<Error>(result))
        {
            return result;
        }

        auto& plan = std::get<LaunchInfo>(result);
        const LaunchPresets presets(library, plan.installation.id);
        const auto selected = presets.Show(request.preset_id);
        if (const auto* error = std::get_if<Error>(&selected))
        {
            return *error;
        }
        const auto& profile = std::get<nlohmann::json>(selected);
        if (profile.contains("error"))
        {
            return Error(3, profile.at("error").get<std::string>(), profile.at("message").get<std::string>());
        }
        if (!profile.at("trusted").get<bool>())
        {
            return Error(5, "PRESET_UNTRUSTED", "该方案尚未由本机用户审阅并信任");
        }
        if (!request.preview &&
            (request.preset_id.empty() || request.preset_id != profile.at("id").get<std::string>() ||
             request.preset_review != profile.at("review").get<std::string>()))
        {
            return Error(7, "PRESET_CHANGED", "启动方案已变化，请重新预览并确认同一方案");
        }
        plan.preset_id = profile.at("id").get<std::string>();
        plan.preset_name = profile.value("name", plan.preset_id);
        plan.preset_review = profile.at("review").get<std::string>();
        auto db = storage::OpenLibrary(library.File(), request.preview ? Access::Read : Access::Write);
        if (request.preview)
        {
            plan.state = Inspect(db, plan.installation.id, false);
            return result;
        }
        const auto& editions = std::get<Game>(current).editions;
        const auto edition = std::ranges::find(editions, plan.edition, &Edition::name);
        save::ScopeLock saveLock(library.File(), edition->id);
        save::Guard(db, edition->id);
        // 后台不可用不阻止离线启动，调用者可据返回值提示本次计时不可用。
        const auto worker = ControlWorker(library.File(), WorkerAction::Ensure);
        plan.monitoring = std::holds_alternative<WorkerStatus>(worker);
        const auto checked = library.Show(plan.game_id, plan.revision);
        if (const auto* error = std::get_if<Error>(&checked))
        {
            return *error;
        }
        // 在同一版本的互斥范围内重新采样，不能依赖桌面上一次显示或过期的会话。
        plan.state = Inspect(db, plan.installation.id, false);
        if (plan.state == RunState::Running)
        {
            return Error(10, "GAME_RUNNING", "该安装实例已在运行");
        }
        if (plan.state == RunState::Starting)
        {
            return Error(10, "GAME_STARTING", "已请求启动，正在等待实际游戏进程");
        }
        plan.state = RunState::Starting;
        const auto locked = presets.Show(plan.preset_id);
        if (const auto* error = std::get_if<Error>(&locked))
        {
            return *error;
        }
        const auto& lockedProfile = std::get<nlohmann::json>(locked);
        if (lockedProfile.contains("error"))
        {
            return Error(3, lockedProfile.at("error").get<std::string>(),
                         lockedProfile.at("message").get<std::string>());
        }
        if (!lockedProfile.at("trusted").get<bool>() ||
            lockedProfile.at("review").get<std::string>() != plan.preset_review ||
            (!request.preview && request.preset_review != lockedProfile.at("review").get<std::string>()))
        {
            return Error(7, "PRESET_CHANGED", "启动方案或其程序在预览后发生变化，请重新审阅");
        }
        plan.preset_name = lockedProfile.value("name", plan.preset_id);
        plan.working_directory = lockedProfile.value("working_directory", "");
        const auto& definition = lockedProfile.value("definition", nlohmann::json::object());
        const auto actions = definition.value("actions", nlohmann::json::array());
        if (request.preview)
        {
            return result;
        }
        if (!plan.installation.steam_app_id.empty())
        {
            if (!actions.empty())
            {
                return Error(2, "STEAM_PRESET_UNSUPPORTED",
                             "Steam 启动暂不支持辅助动作，请改用本机 EXE 安装实例");
            }
            const auto uri = L"steam://run/" + FromUtf8(plan.installation.steam_app_id).wstring();
            auto open = SHELLEXECUTEINFOW();
            open.cbSize = sizeof(open);
            open.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
            open.lpVerb = L"open";
            open.lpFile = uri.c_str();
            open.nShow = SW_SHOWNORMAL;
            Handoff(db, plan.installation.id, true);
            if (!ShellExecuteExW(&open))
            {
                Handoff(db, plan.installation.id, false);
                return Error(1, "STEAM_LAUNCH_FAILED", "无法打开 Steam。请安装或修复客户端，登录后再试");
            }
            auto remember = db.Prepare("UPDATE installations SET last_preset=? WHERE id=?");
            remember.Bind(1, plan.preset_id);
            remember.Bind(2, plan.installation.id);
            remember.Step();
            return result;
        }
        const auto game = FromUtf8(plan.installation.executable);
        auto executable = game;
        auto arguments = definition.value("arguments", std::vector<std::string>());
        const bool wrappedGame = !definition.value("locale_tool", nlohmann::json()).is_null();
        if (wrappedGame)
        {
            const auto& tool = definition.at("locale_tool");
            auto wrapped = tool.value("arguments", std::vector<std::string>());
            wrapped.push_back(plan.installation.executable);
            wrapped.insert(wrapped.end(), arguments.begin(), arguments.end());
            arguments = std::move(wrapped);
            executable = FromUtf8(tool.at("program").get<std::string>());
        }
        const auto environment = definition.value("environment", std::map<std::string, std::string>());
        const auto directory = definition.value("working_directory", std::string());
        const auto folder = directory.empty() ? game.parent_path() : FromUtf8(directory);
        const bool lifecycle = std::ranges::any_of(actions,
                                                   [](const auto& action)
                                                   {
                                                       return action.at("phase") == "exit" ||
                                                              action.at("close_on_exit").template get<bool>();
                                                   });
        if (lifecycle && !plan.monitoring)
        {
            const auto* failure = std::get_if<Error>(&worker);
            const auto reason = failure ? " 后台错误 " + failure->code : "";
            return Error(15, "WORKER_REQUIRED",
                         "此方案需要后台跟踪，启动后台不可用，因此未运行游戏或辅助程序。" + reason, true);
        }
        const auto before = Actions(actions, "before");
        const auto stopBefore = [&before]
        {
            for (const auto child : before)
            {
                StopProcess(child);
            }
        };
        // 前置动作和玩家确认期间，程序内容、方案或关联的安装实例都可能变化。
        const auto verify = [&]() -> std::optional<Error>
        {
            const auto currentProfile = presets.Show(plan.preset_id);
            if (const auto* error = std::get_if<Error>(&currentProfile))
            {
                return *error;
            }
            const auto& current = std::get<nlohmann::json>(currentProfile);
            if (current.contains("error"))
            {
                return Error(3, current.at("error").get<std::string>(),
                             current.at("message").get<std::string>());
            }
            if (!current.at("trusted").get<bool>() || current.at("review") != plan.preset_review ||
                current.at("revision") != plan.revision ||
                current.at("executable") != plan.installation.executable)
            {
                return Error(7, "PRESET_CHANGED", "启动方案或程序内容发生变化，已停止本次启动");
            }
            return std::nullopt;
        };
        if (const auto error = verify())
        {
            stopBefore();
            return *error;
        }
        const auto targets = storage::ReadPrograms(db, plan.installation.id);
        const bool launcher =
            executable != game ||
            std::ranges::none_of(targets,
                                 [&](const auto& target)
                                 {
                                     return target.executable == plan.installation.executable;
                                 });
        if (launcher)
        {
            Handoff(db, plan.installation.id, true);
        }
        const auto startGame = [&]() -> Result<ProcessResult>
        {
            auto first = StartProcess(executable, arguments, folder, environment, false);
            const auto* failure = std::get_if<Error>(&first);
            // 只重试 CreateProcessW 拒绝创建游戏进程的情况，辅助程序、转区工具和 Steam 不提权。
            if (!failure || failure->code != "PROCESS_START_FAILED" || failure->exit_code != 5 ||
                !request.confirm_elevation || wrappedGame)
            {
                return first;
            }
            if (!environment.empty())
            {
                // ShellExecuteExW 不支持传入自定义环境，不能静默改变用户已审阅的方案。
                return Error(5, "ELEVATION_ENV_UNSUPPORTED",
                             "游戏启动权限不足。管理员启动不支持自定义环境变量，请切换为直接启动后重试。");
            }
            if (!request.confirm_elevation(plan.installation.executable))
            {
                return Error(5, "ELEVATION_CANCELLED", "已取消以管理员身份启动游戏");
            }
            try
            {
                CheckPath(game);
                CheckPath(folder);
            }
            catch (const Error& error)
            {
                return error;
            }
            if (const auto error = verify())
            {
                return *error;
            }
            // 确认期间可能已从外部启动。复用本次启动范围，避免重跑前置动作。
            const auto running = RunningPrograms(targets);
            if (const auto* error = std::get_if<Error>(&running))
            {
                return *error;
            }
            if (!std::get<ProcessGroups>(running).empty())
            {
                return Error(10, "GAME_RUNNING", "该安装实例已在运行");
            }
            return StartElevatedGame(game, arguments, folder);
        };
        const auto started = startGame();
        if (const auto* error = std::get_if<Error>(&started))
        {
            Handoff(db, plan.installation.id, false);
            stopBefore();
            return *error;
        }
        plan.pid = std::get<ProcessResult>(started).process.pid;
        storage::MarkPlaying(db, edition->id);
        // 后台可能抢先观察到进程并更新作品，返回实际修订，供下一次操作使用。
        plan.revision = storage::Find(db, plan.game_id).revision;
        if (plan.monitoring)
        {
            const auto sampled = ControlWorker(library.File(), WorkerAction::Checkpoint);
            plan.monitoring =
                std::holds_alternative<WorkerStatus>(sampled) && std::get<WorkerStatus>(sampled).pid != 0;
        }
        std::vector<ProcessIdentity> after;
        try
        {
            after = Actions(actions, "after");
        }
        catch (const Error& error)
        {
            for (const auto child : before)
            {
                StopProcess(child);
            }
            return error;
        }
        auto auxiliaries = before;
        auxiliaries.insert(auxiliaries.end(), after.begin(), after.end());
        if (lifecycle)
        {
            nlohmann::json payload;
            payload["installation"] = plan.installation.id;
            payload["auxiliaries"] = nlohmann::json::array();
            for (const auto identity : auxiliaries)
            {
                payload["auxiliaries"].push_back({{"pid", identity.pid}, {"created", identity.created}});
            }
            payload["actions"] = actions;
            const auto tracked = ControlWorker(library.File(), WorkerAction::Register, payload);
            if (std::holds_alternative<Error>(tracked))
            {
                for (const auto identity : auxiliaries)
                {
                    StopProcess(identity);
                }
                return Error(15, "WORKER_REQUIRED", "无法将辅助进程交给本档案后台跟踪", true);
            }
        }
        auto remember = db.Prepare("UPDATE installations SET last_preset=? WHERE id=?");
        remember.Bind(1, plan.preset_id);
        remember.Bind(2, plan.installation.id);
        remember.Step();
        return result;
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "FILE_ACCESS_FAILED", "无法检查游戏程序路径");
    }
}
} // namespace atri
