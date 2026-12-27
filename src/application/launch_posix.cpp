#include "application/launch.hpp"

#include "application/save_internal.hpp"
#include "application/store.hpp"
#include "core/content.hpp"
#include "core/path.hpp"
#include "platform/process.hpp"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <unistd.h>
#include <utility>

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
            plan.emplace(LaunchInfo{game.id, game.revision, edition.name, installed, "direct", "直接启动", "",
                                    "", std::nullopt});
        }
    }
    if (!plan)
    {
        return Error(3, "INSTALLATION_NOT_FOUND", "找不到此作品的安装实例，请先关联本机程序");
    }
    if (!plan->installation.steam_app_id.empty())
    {
        return Error(2, "STEAM_LAUNCH_UNSUPPORTED", "当前平台尚未交付 Steam 协议启动");
    }

    const auto path = FromUtf8(plan->installation.executable);
    if (!path.is_absolute() || plan->installation.executable.find('\0') != std::string::npos)
    {
        return Error(11, "UNSUPPORTED_EXECUTABLE", "仅支持绝对路径的本机可执行程序");
    }
    if (!fs::is_regular_file(path))
    {
        return Error(3, "EXECUTABLE_NOT_FOUND", "找不到已登记的游戏程序，请检查路径和磁盘");
    }
    if (::access(path.c_str(), X_OK) != 0)
    {
        return Error(errno == EACCES ? 5 : 3, "EXECUTABLE_NOT_RUNNABLE", "程序没有可用的本机执行权限");
    }
    if (fs::canonical(path) != path)
    {
        return Error(7, "EXECUTABLE_CHANGED", "程序路径已重定向，请重新检查安装实例");
    }
    // Bind the confirmation to these executable bytes so replacing the file invalidates the preview.
    plan->preset_review = HashFile(path).digest;
    plan->working_directory = Utf8(path.parent_path());
    return std::move(*plan);
}

RunState Inspect(Database& db, const std::string& installation)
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
    if (!std::get<ProcessGroups>(result).empty())
    {
        return RunState::Running;
    }
    auto pending = db.Prepare(
        "SELECT 1 FROM installations WHERE id=? AND unixepoch()-launch_requested BETWEEN 0 AND 59");
    pending.Bind(1, installation);
    return pending.Step() ? RunState::Starting : RunState::Idle;
}
} // namespace

Result<RunState> GameState(const Library& library, const std::string& installation, bool activate)
{
    return storage::Invoke(library.File(), Access::Read,
                           [&](Database& db)
                           {
                               const auto state = Inspect(db, installation);
                               if (activate && state == RunState::Running)
                               {
                                   throw Error(10, "GAME_WINDOW_UNAVAILABLE",
                                               "本平台暂不支持自动切换到运行中的游戏窗口");
                               }
                               return state;
                           });
}

Result<LaunchInfo> Launch(const Library& library, const std::string& id, const LaunchRequest& request)
{
    if (!request.preview &&
        (!request.confirmed || !request.expected_revision || request.installation_id.empty()))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请预览并确认安装实例和作品修订后再启动");
    }
    if (!request.preset_id.empty() && request.preset_id != "direct")
    {
        return Error(2, "UNSUPPORTED_PRESET", "Linux 和 macOS 当前只支持直接启动方案");
    }
    const auto current = library.Show(id, request.expected_revision);
    if (const auto* error = std::get_if<Error>(&current))
    {
        return *error;
    }
    try
    {
        auto result = Prepare(std::get<Game>(current), request.installation_id);
        if (const auto* error = std::get_if<Error>(&result))
        {
            return *error;
        }
        auto& plan = std::get<LaunchInfo>(result);
        if (!request.preview && (request.preset_id != "direct" || request.preset_review.empty() ||
                                 request.preset_review != plan.preset_review))
        {
            return Error(7, "PRESET_CHANGED", "程序内容在预览后发生变化，请重新审阅并确认");
        }
        auto db = storage::OpenLibrary(library.File(), request.preview ? Access::Read : Access::Write);
        if (request.preview)
        {
            plan.state = Inspect(db, plan.installation.id);
            return result;
        }
        const auto& editions = std::get<Game>(current).editions;
        const auto edition = std::ranges::find(editions, plan.edition, &Edition::name);
        if (edition == editions.end())
        {
            return Error(7, "REVISION_CONFLICT", "作品版本在确认后发生变化，请重新预览");
        }
        save::ScopeLock saveLock(library.File(), edition->id);
        save::Guard(db, edition->id);
        const auto checked = library.Show(plan.game_id, plan.revision);
        if (const auto* error = std::get_if<Error>(&checked))
        {
            return *error;
        }
        // Re-read the bytes under the version lock because the executable may change after preview.
        const auto checkedPlan = Prepare(std::get<Game>(checked), plan.installation.id);
        if (const auto* error = std::get_if<Error>(&checkedPlan))
        {
            return *error;
        }
        if (std::get<LaunchInfo>(checkedPlan).preset_review != plan.preset_review)
        {
            return Error(7, "PRESET_CHANGED", "程序内容在启动前发生变化，请重新审阅并确认");
        }
        plan.state = Inspect(db, plan.installation.id);
        if (plan.state == RunState::Running)
        {
            return Error(10, "GAME_RUNNING", "该安装实例已在运行");
        }
        if (plan.state == RunState::Starting)
        {
            return Error(10, "GAME_STARTING", "已请求启动，正在等待实际游戏进程");
        }
        const auto executable = FromUtf8(plan.installation.executable);
        const auto started = StartProcess(executable, {}, executable.parent_path(), {}, false);
        if (const auto* error = std::get_if<Error>(&started))
        {
            return *error;
        }
        plan.pid = std::get<ProcessResult>(started).process.pid;
        storage::MarkPlaying(db, edition->id);
        plan.revision = storage::Find(db, plan.game_id).revision;
        plan.monitoring = false;
        plan.state = RunState::Starting;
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
