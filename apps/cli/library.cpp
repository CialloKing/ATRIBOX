#include "application/library.hpp"
#include "application/collections.hpp"
#include "application/devices.hpp"
#include "application/discovery.hpp"
#include "application/installation.hpp"
#include "application/launch.hpp"
#include "application/presets.hpp"
#include "application/worker.hpp"
#include "core/path.hpp"

#include "commands.hpp"

#include <charconv>
#include <fstream>

namespace atri::cli
{
namespace
{

struct DeviceOptions
{
    DeviceRequest request;
    Json Run(const Library& library, const std::string& action)
    {
        request.action = action;
        return Unwrap(Devices(library.File(), request));
    }
};

void RegisterDevices(CLI::App& app, Command& command)
{
    auto* group = app.add_subcommand("device", "管理本档案的设备身份与本机路径")->require_subcommand(1, 1);
    auto args = std::make_shared<DeviceOptions>();
    auto& req = args->request;
    auto* list = group->add_subcommand("list", "查看当前身份和可选设备，不读取安装路径");
    auto* create = group->add_subcommand("create", "创建新的设备身份，保留当前选择");
    auto* rename = group->add_subcommand("rename", "修改设备显示名称");
    auto* select = group->add_subcommand("select", "切换当前设备并撤销本机授权，需先关闭游戏和后台");
    for (auto* sub : group->get_subcommands(nullptr))
    {
        if (sub == select || sub == rename)
        {
            sub->add_option("--id", req.id, "目标设备 ID")->required();
        }
        if (sub == rename || sub == create)
        {
            sub->add_option("--name", req.name, "设备显示名称")->required();
        }
        if (sub != list)
        {
            auto* yes = sub->add_flag("--yes", req.confirmed, "确认设备变更");
            if (sub == select)
            {
                sub->add_option("--from", req.from, "当前设备 ID")->required();
                sub->add_flag("--dry-run", req.preview, "仅核对设备身份")->excludes(yes);
            }
        }
        BindCommand(sub, args, command);
    }
}

Json Describe(const Game& game, bool activity = false)
{
    Json result;
    result["id"] = game.id;
    result["title"] = game.title;
    result["status"] = game.status;
    result["revision"] = game.revision;
    result["created_at"] = game.created_at;
    result["updated_at"] = game.updated_at;
    if (activity)
    {
        result["last_played"] = game.last_played.empty() ? Json(nullptr) : Json(game.last_played);
        result["play_seconds"] = game.play_seconds;
    }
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

struct CollectionOptions
{
    std::string id, name, game, before;
    std::optional<std::int64_t> revision;
    bool confirmed = false;

    Json Run(const Library& library, const std::string& action) const
    {
        Collections collections(library.File());
        if (action == "list")
        {
            auto result = Json::array();
            for (const auto& item : Unwrap(collections.List(game)))
            {
                Json row;
                row["id"] = item.id;
                row["name"] = item.name;
                row["game_ids"] = item.games;
                row["count"] = item.games.size();
                result.push_back(std::move(row));
            }
            return result;
        }
        Json result;
        result["id"] = id;
        if (action == "create" || action == "rename")
        {
            result["id"] = Unwrap(collections.Save(id, name));
        }
        else if (action == "remove")
        {
            if (!confirmed)
            {
                throw Error(6, "CONFIRMATION_REQUIRED", "删除分类需要 --yes，不删除作品");
            }
            result["removed"] = Unwrap(collections.Remove(id));
        }
        else if (action == "move")
        {
            result["moved"] = Unwrap(collections.Move(id, game, before));
        }
        else
        {
            result["member"] = Unwrap(collections.SetMember(id, game, action == "add", revision));
            result["game_id"] = game;
        }
        return result;
    }
};

void RegisterCollections(CLI::App& app, Command& command)
{
    auto* group = app.add_subcommand("collection", "收藏夹和普通分类")->require_subcommand(1, 1);
    auto args = std::make_shared<CollectionOptions>();
    auto* list = group->add_subcommand("list", "按手动顺序列出分类和可见成员");
    list->add_option("--game", args->game, "仅列出该作品的分类和成员关系");
    auto* create = group->add_subcommand("create", "创建分类");
    create->add_option("--name", args->name)->required();
    group->add_subcommand("rename", "重命名分类")->add_option("--name", args->name)->required();
    group->add_subcommand("remove", "删除分类，保留作品")->add_flag("--yes", args->confirmed);
    group->add_subcommand("add", "添加成员")->add_option("--game", args->game)->required();
    group->add_subcommand("drop", "移出成员")->add_option("--game", args->game)->required();
    auto* move = group->add_subcommand("move", "移动分类或其中的作品");
    move->add_option("--game", args->game, "不指定时移动分类");
    move->add_option("--before", args->before, "目标分类或作品 ID，省略则移到末尾");
    for (auto* sub : group->get_subcommands(nullptr))
    {
        if (sub->get_name() == "add" || sub->get_name() == "drop")
        {
            sub->add_option("--if-revision", args->revision, "复核作品修订")->check(CLI::PositiveNumber);
        }
        if (sub != list && sub != create)
        {
            sub->add_option("--id", args->id, "分类 ID，收藏夹为 favorites")->required();
        }
        BindCommand(sub, args, command);
    }
}

struct Options : std::enable_shared_from_this<Options>
{
    bool preview = false;
    bool confirmed = false;
    std::string id, title, query, status, executable, steamAppId, installationId;
    std::string edition = "默认版";
    GameChanges changes;
    LibraryView view;

    LaunchRequest request;
    UninstallRequest uninstall;
    ScanOptions options;
    std::string root;

    void BindGroup(CLI::App* group, Command& command)
    {
        for (auto* op : group->get_subcommands(nullptr))
        {
            op->callback(
                [args = shared_from_this(), op, &command]
                {
                    command = [args, op](const Library& library)
                    {
                        return args->Run(library, op->get_parent()->get_name(), op->get_name());
                    };
                });
        }
    }

    void Register(CLI::App& app, Command& command)
    {
        auto* game = app.add_subcommand("game", "离线游戏库")->require_subcommand(1, 1);
        auto* add = AddOperation(game, "add");
        add->add_option("--title", title)->required();
        add->add_option("--edition", edition);
        add->add_option("--executable", executable);
        add->add_option("--steam-app-id", steamAppId);
        auto* install = AddOperation(game, "install");
        install->add_option("--id", id)->required();
        install->add_option("--edition", edition, "已有或新版本名")->required();
        install->add_option("--executable", executable)->required();
        install->add_option("--steam-app-id", steamAppId);
        auto* relocate = AddOperation(game, "relocate");
        relocate->add_option("--executable", executable)->required();
        auto* unlink = AddOperation(game, "unlink");
#ifdef _WIN32
        auto* removeFiles =
            game->add_subcommand("uninstall", "预览或确认卸载单个本机安装的本体，保留作品与存档");
        removeFiles->add_option("--id", uninstall.game)->required();
        removeFiles->add_option("--installation", uninstall.installation)->required();
        removeFiles->add_option("--if-revision", uninstall.revision)->required()->check(CLI::PositiveNumber);
        removeFiles->add_option("--exclude", uninstall.exclude, "保留相对路径或名称，可重复");
        removeFiles->add_option("--plan", uninstall.plan, "预览返回的标识");
        auto* previewFiles = removeFiles->add_flag("--dry-run", uninstall.preview);
        removeFiles->add_flag("--yes", uninstall.confirmed)->excludes(previewFiles);
#endif
        for (auto* operation : {relocate, unlink})
        {
            operation->add_option("--id", id)->required();
            operation->add_option("--installation", installationId)->required();
            operation->add_option("--if-revision", changes.expected_revision)
                ->required()
                ->check(CLI::PositiveNumber);
            auto* check = operation->add_flag("--dry-run", preview);
            operation->add_flag("--yes", confirmed)->excludes(check);
        }
        install->add_option("--if-revision", changes.expected_revision)->check(CLI::PositiveNumber);
        game->add_subcommand("developers", "按本地有效资料列出开发商和可见作品");
        auto* list = AddOperation(game, "list");
        auto* search = AddOperation(game, "search");
        search->add_option("--query", query)->required();
        search->add_flag("--exact-title", view.exact_title, "只匹配完整标题、译名或逐行别名");
        auto& f = view.filter;
        const auto filters = [&](CLI::App* op)
        {
            op->add_option("--status", status);
            op->add_option("--developer", view.developer, "按开发商全名筛选");
            op->add_option("--installed", f.installed, "本机已登记安装实例 yes/no");
            op->add_option("--source", f.source, "已关联的站点代号");
            op->add_option("--rating-min", f.rating_min, "个人评分下限 1–10");
            op->add_option("--rating-max", f.rating_max, "个人评分上限 1–10");
            op->add_option("--seconds-min", f.seconds_min, "累计游玩秒数下限");
            op->add_option("--seconds-max", f.seconds_max, "累计游玩秒数上限");
            op->add_option("--released-from", f.released_from, "最早发售 YYYY[-MM[-DD]]");
            op->add_option("--released-to", f.released_to, "最晚发售 YYYY[-MM[-DD]]");
            op->add_option("--personal-tag", f.personal.tags, "个人标签，可重复");
            op->add_option("--personal-mode", f.personal.mode, "all/any/exclude");
            op->add_option("--site-tag", f.site.tags, "站点标签，可重复");
            op->add_option("--site-mode", f.site.mode, "all/any/exclude");
        };
        filters(list);
        filters(search);
        auto* show = game->add_subcommand("show", "读取作品详情");
        show->add_option("--id", id)->required();
        auto* update = AddOperation(game, "update");
        update->add_option("--id", id)->required();
        update->add_option("--title", changes.title);
        update->add_option("--status", changes.status, "unplayed/wishlist/playing/completed/paused/dropped");
        update->add_option("--if-revision", changes.expected_revision)->check(CLI::PositiveNumber);
        update->add_flag("--dry-run", preview, "预览标题和游玩状态差异，保留当前修订");
        auto* remove = AddOperation(game, "remove");
        remove->add_option("--id", id)->required();
        remove->add_option("--if-revision", changes.expected_revision)->check(CLI::PositiveNumber);
        remove->add_flag("--dry-run", preview, "只预览");
        remove->add_flag("--yes", confirmed, "确认移出游戏库");
        auto* launch = AddOperation(game, "launch");
        launch->add_option("--id", id)->required();
        launch->add_option("--installation", request.installation_id, "安装实例 ID");
        launch->add_option("--if-revision", request.expected_revision, "预览中的作品修订")
            ->check(CLI::PositiveNumber);
        auto* dryRun = launch->add_flag("--dry-run", request.preview, "只检查并展示启动方案");
        launch->add_option("--preset", request.preset_id, "dry-run 返回的方案 ID，direct 表示直接启动");
        launch->add_option("--preset-review", request.preset_review, "dry-run 返回的方案内容指纹");
        launch
            ->add_flag("--yes", request.confirmed,
                       "确认启动，需要 --installation、--if-revision、--preset 和 --preset-review")
            ->excludes(dryRun);
#ifdef _WIN32
        auto* presets = app.add_subcommand("preset", "管理本机安装实例的启动方案")->require_subcommand(1, 1);
        auto* showPresets = presets->add_subcommand("list", "列出方案、默认方案和最近使用方案");
        auto* showPreset = presets->add_subcommand("show", "显示方案程序、参数、环境和审阅指纹");
        auto* importPreset = presets->add_subcommand("import", "从 JSON 文件导入禁用状态的方案");
        auto* trustPreset = presets->add_subcommand("trust", "由本机用户确认审阅指定方案");
        auto* revokePreset = presets->add_subcommand("revoke", "撤销方案信任并恢复直接启动");
        auto* defaultPreset = presets->add_subcommand("default", "设置或恢复该安装实例的默认方案");
        auto* removePreset = presets->add_subcommand("remove", "移除该安装实例的方案");
        showPresets->add_option("--installation", request.installation_id)->required();
        showPreset->add_option("--installation", request.installation_id)->required();
        showPreset->add_option("--id", request.preset_id)->required();
        for (auto* op : {importPreset, trustPreset, revokePreset, defaultPreset, removePreset})
        {
            op->add_option("--installation", request.installation_id)->required();
            op->add_option("--if-revision", request.expected_revision)
                ->required()
                ->check(CLI::PositiveNumber);
        }
        importPreset->add_option("--file", root)->required();
        importPreset->add_option("--replace", request.preset_id);
        for (auto* op : {trustPreset, revokePreset, defaultPreset, removePreset})
        {
            op->add_option("--id", request.preset_id)->required();
            op->add_flag("--yes", confirmed, "确认本机启动方案变更");
        }
        trustPreset->add_option("--review", request.preset_review)->required();
        BindGroup(presets, command);
#endif

#ifdef _WIN32
        auto* daemon = app.add_subcommand("daemon", "控制当前档案的本机后台")->require_subcommand(1, 1);
        daemon->add_subcommand("start", "开始持续监听登记的游戏进程");
        daemon->add_subcommand("status", "查看后台和运行中的版本数量");
        daemon->add_subcommand("checkpoint", "立即保存本地计时点");
        daemon->add_subcommand("stop", "停止后台并结束计时，不关闭游戏")->add_flag("--yes", confirmed);
        BindGroup(daemon, command);
#endif
        auto* catalog = app.add_subcommand("library", "发现本机安装")->require_subcommand(1, 1);
        auto* scan = AddOperation(catalog, "scan");
        scan->add_option("--root", root)->required();
        scan->add_option("--depth", options.depth, "递归层数，默认 3");
        scan->add_option("--ignore", options.ignore, "要跳过的文件或目录名，可重复");
        scan->add_flag("--include-tools", options.include_tools, "列出疑似维护工具，供手动选择");
        scan->add_flag("--steam", options.steam, "只读 Steam 库清单");
        scan->add_flag("--all-steam-libraries", options.all_steam_libraries,
                       "与 --steam 同用，同时读取清单中的其他本机库（仅所有者）");
#ifdef _WIN32
        auto* watch = catalog->add_subcommand("watch", "持续监听一个目录，变更只列入待确认清单");
        watch->add_option("--root", root)->required();
        watch->add_option("--depth", options.depth);
        watch->add_option("--ignore", options.ignore);
        watch->add_flag("--steam", options.steam);
        catalog->add_subcommand("watched", "列出已监听的目录与未登记程序");
        auto* unwatch = catalog->add_subcommand("unwatch", "取消目录监听，不移除作品");
        unwatch->add_option("--id", id)->required();
#endif

        BindGroup(game, command);
        BindGroup(catalog, command);
    }

    Json Run(const Library& library, [[maybe_unused]] const std::string& domain, const std::string& action)
    {
#ifdef _WIN32
        if (domain == "preset")
        {
            LaunchPresets presets(library, request.installation_id);
            if (action == "list")
            {
                return Unwrap(presets.List());
            }
            if (action == "show")
            {
                return Unwrap(presets.Show(request.preset_id));
            }
            if (action == "import")
            {
                const auto path = FromUtf8(root);
                if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > 256 * 1024)
                {
                    throw Error(2, "INVALID_PRESET", "请选择不超过 256 KiB 的 JSON 方案文件");
                }
                std::ifstream input(path, std::ios::binary);
                const auto definition = Json::parse(input, nullptr, false);
                if (!definition.is_object())
                {
                    throw Error(2, "INVALID_PRESET", "无法解析 JSON 方案");
                }
                return Unwrap(presets.Import(definition, *request.expected_revision, request.preset_id));
            }
            if (!confirmed)
            {
                throw Error(6, "CONFIRMATION_REQUIRED", "修改本机启动方案需要 --yes 确认");
            }
            const auto change = action == "trust"     ? PresetChange::Trust
                                : action == "revoke"  ? PresetChange::Revoke
                                : action == "default" ? PresetChange::SetDefault
                                                      : PresetChange::Remove;
            return Unwrap(
                presets.Change(change, request.preset_id, *request.expected_revision, request.preset_review));
        }
        if (domain == "daemon")
        {

            if (action == "stop" && !confirmed)
            {
                throw Error(6, "CONFIRMATION_REQUIRED", "停止计时需要 --yes 确认");
            }
            const auto control = action == "start"        ? WorkerAction::Start
                                 : action == "stop"       ? WorkerAction::Stop
                                 : action == "checkpoint" ? WorkerAction::Checkpoint
                                                          : WorkerAction::Status;
            const auto state = Unwrap(ControlWorker(library.File(), control));
            Json reply;
            reply["running"] = state.pid != 0 && control != WorkerAction::Stop;
            reply["pid"] = state.pid;
            reply["active"] = state.active;
            reply["persistent"] = state.persistent;
            return reply;
        }
        if (action == "watch" || action == "unwatch")
        {
            Json result;
            if (action == "watch")
            {
                options.root = FromUtf8(root);
                result["id"] = Unwrap(Watch(library, options));
            }
            else
            {
                result["removed"] = Unwrap(Unwatch(library, id));
            }
            return result;
        }
        if (action == "watched")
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
            return result;
        }
#endif
        if (action == "scan")
        {
            options.root = FromUtf8(root);
            const auto found = Unwrap(Discover(library, options));
            Json result;
            result["steam_libraries"] = found.steam_libraries;
            result["skipped"] = found.skipped;
            result["skip_reasons"] = found.skip_reasons;
            result["candidates"] = Json::array();
            for (const auto& candidate : found.candidates)
            {
                Json item;
                item["title"] = candidate.title;
                item["edition"] = candidate.edition;
                item["executable"] = candidate.executable;
                item["programs"] = candidate.programs;
                item["requires_selection"] = candidate.requires_selection;
                item["auxiliary"] = candidate.auxiliary;
                item["steam_app_id"] = candidate.steam_app_id;
                if (!candidate.steam_app_id.empty())
                {
                    item["steam_games"] = candidate.steam_games;
                    item["steam_installations"] = candidate.steam_installations;
                }
                item["installation_id"] = candidate.installation_id;
                item["engine"] = candidate.engine;
                item["reason"] = candidate.reason;
                item["score"] = candidate.score;
                item["matching_games"] = candidate.matching_games;
                result["candidates"].push_back(std::move(item));
            }
            return result;
        }

        if (action == "add")
        {
            return Describe(Unwrap(library.Add(title, edition, FromUtf8(executable), steamAppId)));
        }
        if (action == "install")
        {
            return Describe(Unwrap(
                library.Install(id, edition, FromUtf8(executable), changes.expected_revision, steamAppId)));
        }
        if (action == "relocate")
        {
            auto result = Describe(Unwrap(library.Relocate(id, installationId, FromUtf8(executable),
                                                           *changes.expected_revision, preview, confirmed)));
            result["dry_run"] = preview;
            return result;
        }
        if (action == "uninstall")
        {
            return Unwrap(Uninstall(library, uninstall));
        }
        if (action == "unlink")
        {
            const auto change =
                Unwrap(library.Unlink(id, installationId, *changes.expected_revision, preview, confirmed));
            auto result = Describe(change.game);
            result["dry_run"] = preview;
            result["installation_id"] = installationId;
            result["edition_id"] = change.edition_id;
            auto& impact = result["unlink"];
            impact["presets"] = change.presets;
            impact["tracked_programs"] = change.tracked_programs;
            impact["rule_revision"] = change.rule_revision;
            return result;
        }
        if (action == "developers")
        {
            auto rows = Json::array();
            for (const auto& [name, members] : Unwrap(library.Developers(view.game)))
            {
                Json row;
                row["name"] = name;
                row["count"] = members.size();
                row["game_ids"] = members;
                rows.push_back(std::move(row));
            }
            return rows;
        }
        if (action == "list" || action == "search")
        {
            auto rows = Json::array();
            for (const auto& entry : Unwrap(library.List(query, status, "", "", view)))
            {
                rows.push_back(Describe(entry, view.include_activity));
            }
            return rows;
        }
        if (action == "show")
        {
            return Describe(Unwrap(library.Show(id)));
        }
        if (action == "update")
        {
            if (preview)
            {
                const auto edit = Unwrap(library.PreviewUpdate(id, changes));
                auto result = Describe(edit.current);
                result["dry_run"] = true;
                auto& diff = result["changes"] = Json::object();
                const auto compare = [&](const char* field, const std::string& value)
                {
                    if (result.at(field) != value)
                    {
                        diff[field]["before"] = result.at(field);
                        diff[field]["after"] = value;
                    }
                };
                compare("title", edit.title);
                compare("status", edit.status);
                return result;
            }
            return Describe(Unwrap(library.Update(id, changes)));
        }
        if (action == "remove")
        {
            auto data = Describe(Unwrap(library.Remove(id, changes.expected_revision, preview, confirmed)));
            data["dry_run"] = preview;
            data["removed"] = !preview;
            data["files_deleted"] = 0;
            data["propagate"] = false;
            data["sessions_deleted"] = 0;
            data["snapshots_deleted"] = 0;
            return data;
        }
        if (action == "launch")
        {
            const auto info = Unwrap(Launch(library, id, request));
            Json data;
            data["id"] = info.game_id;
            data["revision"] = info.revision;
            data["edition"] = info.edition;
            data["installation_id"] = info.installation.id;
            data["executable"] = info.installation.executable;
            data["working_directory"] = info.working_directory;
            data["preset_id"] = info.preset_id;
            data["preset_name"] = info.preset_name;
            data["preset_review"] = info.preset_review;
            if (!info.installation.steam_app_id.empty())
            {
                data["steam_app_id"] = info.installation.steam_app_id;
            }
            data["dry_run"] = request.preview;
            data["monitoring"] = info.monitoring;
            data["run_state"] = info.state == RunState::Running    ? "running"
                                : info.state == RunState::Starting ? "starting"
                                                                   : "idle";
            data["pid"] = info.pid ? Json(*info.pid) : Json(nullptr);
            return data;
        }
        throw Error(2, "INVALID_ARGUMENT", "缺少命令");
    }
};
} // namespace

void PrepareGameQuery(LibraryView& view, Json& options)
{
    // 用同一份序列化定义校验，空库、无匹配和授权过滤后的错误语义保持一致。
    static const auto columns = Describe(Game(), true);
    const auto select = [&](const std::string& field)
    {
        if (field == "last_played" || field == "play_seconds")
        {
            view.include_activity = true;
        }
        return columns.contains(field);
    };
    const auto sort = options.value("sort", "title");
    const auto key = sort.substr(sort.starts_with('-'));
    const bool known = select(key);
    if (Library::SupportsSort(sort))
    {
        view.sort = sort;
        options.erase("sort");
    }
    else if (!known)
    {
        throw Error(2, "INVALID_SORT", "未知的作品排序字段");
    }
    if (options.contains("fields"))
    {
        for (const auto& field : options.at("fields"))
        {
            if (!select(field.get_ref<const std::string&>()))
            {
                throw Error(2, "INVALID_FIELD", "请选择有效的作品顶层字段");
            }
        }
    }
    if (options.contains("filter"))
    {
        const auto filter = options.at("filter").get<std::string>();
        const auto sep = filter.find('=');
        const auto field = filter.substr(0, sep);
        if (sep == filter.npos || sep + 1 == filter.size() || !select(field))
        {
            throw Error(2, "INVALID_FILTER", "请用已知作品字段和非空值进行精确筛选");
        }
        const auto value = filter.substr(sep + 1);
        if (field == "status" && !Library::ValidStatus(value))
        {
            throw Error(2, "INVALID_FILTER", "未知的游玩状态");
        }
        if (field == "revision" || field == "play_seconds")
        {
            std::int64_t number = 0;
            const auto end = value.data() + value.size();
            const auto parsed = std::from_chars(value.data(), end, number);
            if (parsed.ec != std::errc() || parsed.ptr != end || number < (field == "revision" ? 1 : 0) ||
                std::to_string(number) != value)
            {
                throw Error(2, "INVALID_FILTER", "请检查修订号或游玩秒数");
            }
        }
    }
}

void RegisterLibrary(CLI::App& app, Command& command, const LibraryView& view)
{
    RegisterDevices(app, command);
    RegisterCollections(app, command);
    auto options = std::make_shared<Options>();
    options->view = view;
    options->Register(app, command);
}
} // namespace atri::cli
