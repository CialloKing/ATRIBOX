#include "application/discovery.hpp"
#include "application/launch.hpp"
#include "application/library.hpp"
#include "application/profile.hpp"
#include "application/worker.hpp"
#include "core/path.hpp"

#include "commands.hpp"

#include <algorithm>
#include <iostream>
#include <string_view>

namespace
{
using namespace atri;
using namespace atri::cli;
namespace fs = std::filesystem;

Json Describe(const Game& game)
{
    Json result;
    result["id"] = game.id;
    result["title"] = game.title;
    result["status"] = game.status;
    result["revision"] = game.revision;
    result["created_at"] = game.created_at;
    result["updated_at"] = game.updated_at;
    result["editions"] = Json::array();
    for (const auto& edition : game.editions)
    {
        Json version;
        version["id"] = edition.id;
        version["name"] = edition.name;
        version["installations"] = Json::array();
        for (const auto& installation : edition.installations)
        {
            Json installed;
            installed["id"] = installation.id;
            installed["device_id"] = installation.device_id;
            installed["executable"] = installation.executable;
            if (!installation.steam_app_id.empty())
            {
                installed["steam_app_id"] = installation.steam_app_id;
            }
            version["installations"].push_back(std::move(installed));
        }
        result["editions"].push_back(std::move(version));
    }
    return result;
}

int Failure(const Error& error, bool json)
{
    if (!json)
    {
        std::cerr << error.code << "  " << error.message << '\n';
        return error.exit_code;
    }
    Json response;
    response["schema_version"] = 1;
    response["ok"] = false;
    response["error"]["code"] = error.code;
    response["error"]["message"] = error.message;
    response["error"]["retryable"] = error.retryable;
    std::cout << response.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
    return error.exit_code;
}

int Success(Json data, bool json)
{
    if (data.is_object() && data.contains("items") && data.contains("failed") && data.at("failed") != 0)
    {
        const auto& items = data.at("items");
        const bool partial = data.at("failed") != items.size();
        const int code = partial ? 12 : items.front().at("error").at("exit_code").get<int>();
        Json response;
        response["schema_version"] = 1;
        response["ok"] = false;
        auto& failure = response["error"];
        failure["code"] = partial ? "PARTIAL_SUCCESS" : "BATCH_FAILED";
        failure["message"] = "一个或多个目标失败，请查看逐项结果";
        failure["retryable"] =
            std::ranges::any_of(items,
                                [](const Json& item)
                                {
                                    return !item.at("ok") && item.at("error").at("retryable");
                                });
        failure["details"] = std::move(data);
        std::cout << response.dump(json ? -1 : 2) << '\n';
        return code;
    }
    if (!json)
    {
        if (data.is_array() && (data.empty() || data.front().contains("status")))
        {
            for (const auto& item : data)
            {
                std::cout << item.at("id").get<std::string>() << '\t' << item.at("status").get<std::string>()
                          << '\t' << item.at("title").get<std::string>() << '\n';
            }
        }
        else
        {
            std::cout << data.dump(2) << '\n';
        }
        return 0;
    }
    Json response;
    response["schema_version"] = 1;
    response["ok"] = true;
    if (data.is_array())
    {
        response["meta"]["count"] = data.size();
        response["meta"]["next_cursor"] = nullptr;
    }
    response["data"] = std::move(data);
    std::cout << response.dump() << '\n';
    return 0;
}

int Run(CLI::App& app, int argc, char** argv)
{
    bool json = false;
    bool preview = false;
    bool confirmed = false;
    std::string dataDir, id, title, query, status, executable, steamAppId, installationId;
    std::string edition = "默认版";
    GameChanges changes;

    app.require_subcommand(1, 1)->fallthrough();
    app.add_flag("--json", json, "输出 UTF-8 JSON");
    const auto* dataOption = app.add_option("--data-dir", dataDir, "本地数据目录");
    auto* version = app.add_subcommand("version", "查看版本");
    auto* agent = app.add_subcommand("agent", "自动化能力")->require_subcommand(1, 1);
    auto* capabilities = agent->add_subcommand("capabilities", "列出当前已实现的操作");
    auto* game = app.add_subcommand("game", "离线游戏库")->require_subcommand(1, 1);
    auto* add = game->add_subcommand("add", "登记作品，可选本机程序");
    add->add_option("--title", title)->required();
    add->add_option("--edition", edition);
    add->add_option("--executable", executable);
    add->add_option("--steam-app-id", steamAppId);
    auto* install = game->add_subcommand("install", "为已有作品登记本机程序，不复制文件");
    install->add_option("--id", id)->required();
    install->add_option("--edition", edition, "已有或新版本名")->required();
    install->add_option("--executable", executable)->required();
    install->add_option("--steam-app-id", steamAppId);
    auto* relocate = game->add_subcommand("relocate", "更新已移动的程序路径，保留安装实例和版本");
    relocate->add_option("--id", id)->required();
    relocate->add_option("--installation", installationId)->required();
    relocate->add_option("--executable", executable)->required();
    relocate->add_option("--if-revision", changes.expected_revision)->required()->check(CLI::PositiveNumber);
    auto* checkPath = relocate->add_flag("--dry-run", preview);
    relocate->add_flag("--yes", confirmed)->excludes(checkPath);
    install->add_option("--if-revision", changes.expected_revision)->check(CLI::PositiveNumber);
    auto* list = game->add_subcommand("list", "列出作品");
    list->add_option("--status", status);
    auto* search = game->add_subcommand("search", "搜索标题、别名、来源 ID 及相关资料");
    search->add_option("--query", query)->required();
    search->add_option("--status", status);
    auto* show = game->add_subcommand("show", "读取作品详情");
    show->add_option("--id", id)->required();
    auto* update = game->add_subcommand("update", "修改标题或游玩状态");
    update->add_option("--id", id)->required();
    update->add_option("--title", changes.title);
    update->add_option("--status", changes.status, "unplayed/wishlist/playing/completed/paused/dropped");
    update->add_option("--if-revision", changes.expected_revision)->check(CLI::PositiveNumber);
    auto* remove = game->add_subcommand("remove", "移出游戏库，保留磁盘文件");
    remove->add_option("--id", id)->required();
    remove->add_option("--if-revision", changes.expected_revision)->check(CLI::PositiveNumber);
    remove->add_flag("--dry-run", preview, "只预览");
    remove->add_flag("--yes", confirmed, "确认移出游戏库");
#ifdef _WIN32
    LaunchRequest request;
    auto* launch = game->add_subcommand("launch", "预览或确认启动本机已登记的程序");
    launch->add_option("--id", id)->required();
    launch->add_option("--installation", request.installation_id, "安装实例 ID");
    launch->add_option("--if-revision", request.expected_revision, "预览中的作品修订")
        ->check(CLI::PositiveNumber);
    auto* dryRun = launch->add_flag("--dry-run", request.preview, "只检查并展示启动方案");
    launch->add_flag("--yes", request.confirmed, "确认启动，需要 --installation 和 --if-revision")
        ->excludes(dryRun);
#endif

    Command command;
#ifdef _WIN32
    auto* daemon = app.add_subcommand("daemon", "控制当前档案的本机后台")->require_subcommand(1, 1);
    daemon->add_subcommand("start", "开始持续监听登记的游戏进程");
    daemon->add_subcommand("status", "查看后台和运行中的版本数量");
    daemon->add_subcommand("checkpoint", "立即保存本地计时点");
    daemon->add_subcommand("stop", "停止后台并结束计时，不关闭游戏")->add_flag("--yes", confirmed);
    for (auto* op : daemon->get_subcommands(nullptr))
    {
        op->callback(
            [op, &command, &confirmed]
            {
                command = [op, &confirmed](const Library& library)
                {
                    const auto name = op->get_name();
                    if (name == "stop" && !confirmed)
                    {
                        throw Error(6, "CONFIRMATION_REQUIRED", "停止计时需要 --yes 确认");
                    }
                    const auto action = name == "start"        ? WorkerAction::Start
                                        : name == "stop"       ? WorkerAction::Stop
                                        : name == "checkpoint" ? WorkerAction::Checkpoint
                                                               : WorkerAction::Status;
                    const auto state = Unwrap(ControlWorker(library.File(), action));
                    Json reply;
                    reply["running"] = state.pid != 0 && action != WorkerAction::Stop;
                    reply["pid"] = state.pid;
                    reply["active"] = state.active;
                    reply["persistent"] = state.persistent;
                    return reply;
                };
            });
    }
#endif
    ScanOptions options;
    std::string root;
    auto* catalog = app.add_subcommand("library", "发现本机安装")->require_subcommand(1, 1);
    auto* scan = catalog->add_subcommand("scan", "只读扫描指定位置，返回待确认的程序");
    scan->add_option("--root", root)->required();
    scan->add_option("--depth", options.depth, "递归层数，默认 3");
    scan->add_option("--ignore", options.ignore, "要跳过的文件或目录名，可重复");
    scan->add_flag("--steam", options.steam, "只读 Steam 库清单");
#ifdef _WIN32
    auto* watch = catalog->add_subcommand("watch", "持续监听一个目录，变更只列入待确认清单");
    watch->add_option("--root", root)->required();
    watch->add_option("--depth", options.depth);
    watch->add_option("--ignore", options.ignore);
    watch->add_flag("--steam", options.steam);
    auto* watched = catalog->add_subcommand("watched", "列出已监听的目录与未登记程序");
    auto* unwatch = catalog->add_subcommand("unwatch", "取消目录监听，不移除作品");
    unwatch->add_option("--id", id)->required();
#endif
    RegisterMetadata(app, command);
    RegisterSessions(app, command);
    RegisterSaves(app, command);
    RegisterSync(app, command);
    app.parse(argc, argv);
    if (*version || *capabilities)
    {
        Json result;
        result["version"] = ATRIBOX_VERSION;
        result["cli_schema_version"] = 1;
        if (*capabilities)
        {
            result["operations"] = Json::array();
            // 从已注册的命令发现能力，避免宣布尚未交付的模块。
            for (const auto* group : app.get_subcommands(nullptr))
            {
                if (group == agent)
                {
                    continue;
                }
                for (const auto* sub : group->get_subcommands(nullptr))
                {
                    result["operations"].push_back(group->get_name() + "." + sub->get_name());
                }
            }
        }
        return Success(std::move(result), json);
    }

    std::optional<fs::path> requested;
    if (dataOption->count())
    {
        requested = FromUtf8(dataDir);
    }
    const auto directory = Unwrap(DataDirectory(requested));
    Library library(directory / "atri.db");
#ifdef _WIN32
    if (*watch || *unwatch)
    {
        Json result;
        if (*watch)
        {
            options.root = FromUtf8(root);
            result["id"] = Unwrap(Watch(library, options));
        }
        else
        {
            result["removed"] = Unwrap(Unwatch(library, id));
        }
        return Success(std::move(result), json);
    }
    if (*watched)
    {
        auto result = Json::array();
        for (const auto& item : Unwrap(Watches(library)))
        {
            Json info;
            info["id"] = item.id;
            info["root"] = Utf8(item.options.root);
            info["depth"] = item.options.depth;
            info["ignore"] = item.options.ignore;
            info["steam"] = item.options.steam;
            info["state"] = item.state;
            info["pending"] = item.pending;
            result.push_back(std::move(info));
        }
        return Success(std::move(result), json);
    }
#endif
    if (*scan)
    {
        options.root = FromUtf8(root);
        const auto found = Unwrap(Discover(library, options));
        Json result;
        result["steam_libraries"] = found.steam_libraries;
        result["skipped"] = found.skipped;
        result["candidates"] = Json::array();
        for (const auto& candidate : found.candidates)
        {
            Json item;
            item["title"] = candidate.title;
            item["edition"] = candidate.edition;
            item["executable"] = candidate.executable;
            item["steam_app_id"] = candidate.steam_app_id;
            item["installation_id"] = candidate.installation_id;
            item["engine"] = candidate.engine;
            item["reason"] = candidate.reason;
            item["score"] = candidate.score;
            item["matching_games"] = candidate.matching_games;
            result["candidates"].push_back(std::move(item));
        }
        return Success(std::move(result), json);
    }
    if (command)
    {
        return Success(command(library), json);
    }
    if (*add)
    {
        return Success(Describe(Unwrap(library.Add(title, edition, FromUtf8(executable), steamAppId))), json);
    }
    if (*install)
    {
        return Success(Describe(Unwrap(library.Install(id, edition, FromUtf8(executable),
                                                       changes.expected_revision, steamAppId))),
                       json);
    }
    if (*relocate)
    {
        auto result = Describe(Unwrap(library.Relocate(id, installationId, FromUtf8(executable),
                                                       *changes.expected_revision, preview, confirmed)));
        result["dry_run"] = preview;
        return Success(std::move(result), json);
    }
    if (*list || *search)
    {
        auto rows = Json::array();
        for (const auto& entry : Unwrap(library.List(query, status)))
        {
            rows.push_back(Describe(entry));
        }
        return Success(std::move(rows), json);
    }
    if (*show)
    {
        return Success(Describe(Unwrap(library.Show(id))), json);
    }
    if (*update)
    {
        return Success(Describe(Unwrap(library.Update(id, changes))), json);
    }
    if (*remove)
    {
        auto data = Describe(Unwrap(library.Remove(id, changes.expected_revision, preview, confirmed)));
        data["dry_run"] = preview;
        data["removed"] = !preview;
        data["files_deleted"] = 0;
        return Success(std::move(data), json);
    }
#ifdef _WIN32
    if (*launch)
    {
        const auto info = Unwrap(Launch(library, id, request));
        Json data;
        data["id"] = info.game_id;
        data["revision"] = info.revision;
        data["edition"] = info.edition;
        data["installation_id"] = info.installation.id;
        data["executable"] = info.installation.executable;
        data["working_directory"] = info.working_directory;
        if (!info.installation.steam_app_id.empty())
        {
            data["steam_app_id"] = info.installation.steam_app_id;
        }
        data["dry_run"] = request.preview;
        data["monitoring"] = info.monitoring;
        data["pid"] = info.pid ? Json(*info.pid) : Json(nullptr);
        return Success(std::move(data), json);
    }
#endif
    throw Error(2, "INVALID_ARGUMENT", "缺少命令");
}
} // namespace

int main(int argc, char** argv)
{
    CLI::App app("AtriBox 离线游戏库", "atribox-cli");
    argv = app.ensure_utf8(argv);
    // 参数解析未完成时也要给调用者返回可解析的错误。
    const bool json = std::find(argv + 1, argv + argc, std::string_view("--json")) != argv + argc;
    try
    {
        return Run(app, argc, argv);
    }
    catch (const CLI::ParseError& e)
    {
        if (e.get_exit_code() == 0)
        {
            return app.exit(e);
        }
        return Failure(atri::Error(2, "INVALID_ARGUMENT", e.what()), json);
    }
    catch (const atri::Error& e)
    {
        return Failure(e, json);
    }
    catch (const std::filesystem::filesystem_error&)
    {
        return Failure(atri::Error(9, "FILE_ACCESS_FAILED", "无法访问数据目录"), json);
    }
    catch (const std::exception& e)
    {
        return Failure(atri::Error(1, "INTERNAL_ERROR", e.what()), json);
    }
}
