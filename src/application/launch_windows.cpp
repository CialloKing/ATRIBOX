#include "application/launch.hpp"
#include "application/save_internal.hpp"
#include "application/worker.hpp"

#include "core/path.hpp"

#include <algorithm>
#include <memory>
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
            plan.emplace(game.id, game.revision, edition.name, installed, "", std::nullopt);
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
} // namespace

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
        if (request.preview || std::holds_alternative<Error>(result))
        {
            return result;
        }

        auto& plan = std::get<LaunchInfo>(result);
        const auto& editions = std::get<Game>(current).editions;
        const auto edition = std::ranges::find(editions, plan.edition, &Edition::name);
        save::ScopeLock saveLock(library.File(), edition->id);
        auto db = storage::OpenLibrary(library.File(), Access::Read);
        save::Guard(db, edition->id);
        // 后台不可用不阻止离线启动，调用者可据返回值提示本次计时不可用。
        const auto worker = ControlWorker(library.File(), WorkerAction::Ensure);
        plan.monitoring = std::holds_alternative<WorkerStatus>(worker);
        const auto checked = library.Show(plan.game_id, plan.revision);
        if (const auto* error = std::get_if<Error>(&checked))
        {
            return *error;
        }
        if (!plan.installation.steam_app_id.empty())
        {
            // 只发出已登记 AppID 的启动请求。客户端的 PID 不能作为游戏 PID。
            const auto uri = L"steam://run/" + FromUtf8(plan.installation.steam_app_id).wstring();
            auto open = SHELLEXECUTEINFOW();
            open.cbSize = sizeof(open);
            open.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
            open.lpVerb = L"open";
            open.lpFile = uri.c_str();
            open.nShow = SW_SHOWNORMAL;
            if (!ShellExecuteExW(&open))
            {
                return Error(1, "STEAM_LAUNCH_FAILED", "无法请求 Steam 启动，请检查本机客户端");
            }
            return result;
        }
        const auto path = FromUtf8(plan.installation.executable);
        auto command = L"\"" + path.native() + L"\"";
        auto startup = STARTUPINFOW();
        startup.cb = sizeof(startup);
        auto process = PROCESS_INFORMATION();
        // 明确指定映像路径，命令行仅提供 argv[0]，不经 shell，也不继承 CLI 的管道句柄。
        if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                            path.parent_path().c_str(), &startup, &process))
        {
            const auto code = GetLastError();
            if (code == ERROR_ELEVATION_REQUIRED || code == ERROR_ACCESS_DENIED)
            {
                return Error(5, "LAUNCH_DENIED", "系统拒绝启动，请检查程序权限。AtriBox 不会自动提权");
            }
            return Error(1, "LAUNCH_FAILED", "无法创建游戏进程，Windows 错误码 " + std::to_string(code));
        }
        std::unique_ptr<void, decltype(&CloseHandle)> thread(process.hThread, CloseHandle);
        std::unique_ptr<void, decltype(&CloseHandle)> child(process.hProcess, CloseHandle);
        plan.pid = process.dwProcessId;
        if (plan.monitoring)
        {
            // 缩短直接启动到首次采样的间隔。启动器的交接仍由后台继续观察。
            const auto sampled = ControlWorker(library.File(), WorkerAction::Checkpoint);
            plan.monitoring =
                std::holds_alternative<WorkerStatus>(sampled) && std::get<WorkerStatus>(sampled).pid != 0;
        }
        return result;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "FILE_ACCESS_FAILED", "无法检查游戏程序路径");
    }
}
} // namespace atri
