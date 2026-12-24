#include "application/sync.hpp"
#include "commands.hpp"
#include "core/path.hpp"

namespace atri::cli
{
namespace
{
struct RemoteArgs
{
    std::string name, url, output, recovery, source;
    RemoteOptions options;
    RemotePolicy policy;
    RouteChange route;
    int keep = -1;
    bool confirmed = false;
    Json Run(const Library& library, const std::string& action) const
    {
        const Sync service(library.File());
        if (action == "keygen" || action == "rekey")
        {
            return Unwrap(Sync::Key(FromUtf8(output), FromUtf8(recovery), FromUtf8(source), confirmed));
        }
        if (action == "list")
        {
            return Unwrap(service.List());
        }
        if (action == "remove")
        {
            return Unwrap(service.Remove(name, confirmed));
        }
        if (action == "route")
        {
            auto change = route;
            change.remote = name;
            change.confirmed = confirmed;
            return Unwrap(service.Route(change));
        }
        if (action == "configure")
        {
            return Unwrap(service.Configure(name, policy, confirmed));
        }
        const auto retention = keep == -1 ? (options.kind == "git" ? 3 : 10) : keep;
        return Unwrap(service.Add(name, url, retention, confirmed, options));
    }
};

struct SyncOptions
{
    SyncRequest request;
    LibrarySync librarySync;
    std::vector<std::string> choices;
    std::string output;
    std::vector<std::string> names;
    Json Run(const Library& library, const std::string& action) const
    {
        const Sync service(library.File());
        if (action == "status")
        {
            return Unwrap(service.Status(request.remote));
        }
        if (action == "inspect")
        {
            return Unwrap(service.Inspect(request.remote));
        }
        if (action == "library-list")
        {
            return Unwrap(service.LibraryItems(request.remote));
        }
        if (action == "library")
        {
            auto selected = librarySync;
            selected.remote = request.remote;
            selected.preview = request.preview;
            selected.confirmed = request.confirmed;
            for (const auto& option : choices)
            {
                const auto split = option.rfind('=');
                if (split == 0 || split == option.npos || split + 1 == option.size() ||
                    !selected.choices.emplace(option.substr(0, split), option.substr(split + 1)).second)
                {
                    throw Error(2, "INVALID_ARGUMENT", "请为每个冲突字段指定一个版本");
                }
            }
            return Unwrap(service.Exchange(selected));
        }
        if (action == "progress" && request.remote.empty() && request.preview && request.tag.empty())
        {
            return Unwrap(service.ProgressTargets(request.installation));
        }
        if (action == "batch" || action == "retry")
        {
            return Unwrap(service.Batch(names, request, action == "retry"));
        }
        if ((action == "merge" && (request.mergeSource.empty() || request.remoteGame.empty())) ||
            (action == "unmerge" && request.undoMerge.empty()) ||
            (action == "download" && request.tag.empty()) ||
            (action == "pull-game" && request.gameBatch.empty()))
        {
            throw Error(2, "INVALID_IDENTIFIER", "缺少作品、合并记录、快照或批次 ID");
        }
        auto operation = request;
        operation.progress = action == "progress";
        operation.checkOnly = action == "check";
        if (operation.checkOnly)
        {
            operation.confirmed = true;
            operation.selection = "all";
        }
        operation.clean = action == "clean";
        operation.pushGame = action == "push-game";
        operation.restoreGame = action == "restore-game";
        operation.importWork = action == "import";
        operation.output = FromUtf8(output);
        return Unwrap(service.Run(operation));
    }
};
} // namespace

void RegisterSync(CLI::App& app, Command& command)
{
    auto* group = app.add_subcommand("remote", "管理独立的私人同步目标")->require_subcommand(1, 1);
    auto args = std::make_shared<RemoteArgs>();
    auto& o = args->options;
    auto* list = group->add_subcommand("list", "列出本地同步目标、版本关联及待重试传输");
    auto* add = group->add_subcommand("add", "登记独立的私人同步目标");
    auto* configure = group->add_subcommand("configure", "调整同步目标的同步策略，保留版本关联");
    auto* route = group->add_subcommand("route", "按作品或分类预览并限制目标的会话和存档同步");
    route->add_option("--game", args->route.games, "本机作品 ID，可重复");
    route->add_option("--collection", args->route.collection, "本机分类 ID 或 favorites，按确认时的成员设置");
    route->add_option("--exclude", args->route.exclude, "此次跳过的作品 ID，可重复");
    route->add_option("--direction", args->route.direction, "both、upload、download 或 disabled");
    route->add_option("--scope", args->route.scope, "both、sessions 或 saves");
    route->add_option("--trigger", args->route.trigger, "inherit 跟随目标或 manual 仅手动");
    route->add_flag("--dry-run", args->route.preview, "预览逐作品的设置和实际范围");
    route->add_option("--route-state", args->route.expectedState, "确认时提供本次预览的 route_state");
    group->add_subcommand("remove", "解除本地关联，保留远端数据");
    auto* generate =
        group->add_subcommand("keygen", "使用 ATRIBOX_PASSWORD 创建密码保护的密钥文件及独立恢复密钥");
    auto* rekey = group->add_subcommand("rekey", "换用 ATRIBOX_NEW_PASSWORD 保护同一密钥，原文件保持不变");
    generate->add_option("--recovery", args->recovery, "独立恢复密钥文件（请离线保管）")->required();
    rekey->add_option("--key-file", args->source, "原密钥文件或恢复文件")->required();
    add->add_option("--url", args->url, "绝对路径或无凭据服务地址")->required();
    add->add_option("--kind", o.kind, "git（默认）、local、smb、webdav、s3、sftp");
    add->add_option("--keep", args->keep, "自动快照保留数，Git 默认 3，其他目标默认 10")
        ->check(CLI::Range(1, 10000));
    add->add_option("--credential", o.credential, "凭据名称，不传入密码");
    add->add_option("--region", o.region, "S3 区域，默认 us-east-1");
    add->add_option("--host-key", o.hostKey, "SFTP 主机 SHA256 指纹的 Base64 部分");
    auto policy = [](CLI::App* sub, auto& settings)
    {
        sub->add_option("--scope", settings.scope, "both、sessions 或 saves");
        sub->add_option("--direction", settings.direction, "both、upload、download 或 disabled");
        auto& schedule = settings.schedule;
        sub->add_option("--on-change", schedule.changes, "changes 策略下，记录变化时排队的模块，默认 both");
        sub->add_option("--on-game-exit", schedule.gameExit, "游戏退出时另行排队的模块，默认 off");
        sub->add_option("--on-startup", schedule.startup, "桌面启动时下载时间或检查存档，默认 off");
        sub->add_option("--on-shutdown", schedule.shutdown, "桌面退出时同步已关联的版本，默认 off");
        sub->add_option("--on-interval", schedule.interval,
                        "定时同步的模块，默认 off，支持 sessions、saves、both");
        sub->add_option("--interval-minutes", schedule.minutes, "定时同步间隔，默认 60 分钟")
            ->check(CLI::Range(1, 10080));
        sub->add_option("--trigger", settings.trigger,
                        "normal、manual（仅指名重试）、retry（后台重试）或 changes（Windows "
                        "常驻后台同步已绑定版本的新会话与快照）");
    };
    policy(add, o);
    policy(configure, args->policy);
    configure->add_option("--keep", args->policy.keep, "每版本自动快照保留数")->check(CLI::Range(1, 10000));
    configure->add_option("--policy-state", args->policy.expectedPolicy,
                          "核对 remote list 返回的 policy_state");
    add->add_option("--limit-kib", o.limitKiB, "每秒 KiB，0 不限速");
    add->add_option("--encrypt", o.encrypt,
                    "none、sessions、saves、sessions,saves。标准存储另支持 all、game、files（存档和本体），"
                    "可单独或组合指定 library（个人资料）");
    add->add_option("--key-file", o.keyFile, "加密目标所用的本地密钥文件");
    for (auto* sub : group->get_subcommands(nullptr))
    {
        if (sub != list)
        {
            sub->add_flag("--yes", args->confirmed);
            if (sub == generate || sub == rekey)
            {
                sub->add_option("--out", args->output, "新的本地密钥文件")->required();
            }
            else
            {
                sub->add_option("--name", args->name)->required();
            }
        }
        BindCommand(sub, args, command);
    }
    auto* sync =
        app.add_subcommand("sync", "按目标、模块和范围同步，游戏本体需单独确认")->require_subcommand(1, 1);
    auto options = std::make_shared<SyncOptions>();
    auto& request = options->request;
    auto* inspect = sync->add_subcommand("inspect", "检查目标版本、快照和本体批次");
    auto* libraryList = sync->add_subcommand("library-list", "列出非 Git 目标的资料作品 ID 和标题");
    auto* library = sync->add_subcommand("library", "按作品或分类同步非 Git 目标中的个人游戏库");
    auto* game = library->add_option("--game", options->librarySync.game, "作品 ID");
    auto* collection =
        library->add_option("--collection", options->librarySync.collection, "本机分类 ID 或 favorites");
    collection->excludes(game);
    library->add_option("--exclude", options->librarySync.exclude, "从本次分类选择中排除作品 ID，可重复")
        ->needs(collection);
    library->add_flag("--metadata", options->librarySync.metadata, "标题、状态、版本名、外部 ID 与资料字段");
    library->add_flag("--personal", options->librarySync.personal, "个人评分、笔记与标签");
    library->add_flag("--cover", options->librarySync.cover, "档案中的 PNG 封面，不含裁剪设置");
    library->add_flag("--screenshots", options->librarySync.screenshots,
                      "截图原图、剧透标记和快照关联，不含背景设置");
    library->add_option("--choose", options->choices, "冲突字段=local 或冲突字段=事件 ID，可重复");
    library->add_option("--sync-state", options->librarySync.expectedState,
                        "确认时指定预览返回的 sync_state");
    auto* clean = sync->add_subcommand("clean", "预览或确认清理指定 Git 版本的过期自动快照");
    clean->add_option("--remote-edition", request.remoteEdition, "远端版本 ID")->required();
    clean->add_option("--keep", request.keep, "仅本次调整自动快照保留数")->check(CLI::Range(1, 10000));
    clean->add_option("--sync-state", request.expectedState, "确认清理时必须指定本次预览返回的 sync_state");
    auto* status = sync->add_subcommand("status", "离线查看各目标的游戏时间、存档及身份关联状态");
    auto* check = sync->add_subcommand("check", "核对已关联版本的待下载记录，仅更新本机同步状态");
    check->add_option("--modules", request.modules, "sessions、saves 或 both");
    auto* run = sync->add_subcommand("run", "按目标批量同步游戏时间或存档");
    run->add_option("--sync-state", request.expectedState, "确认时核对预览返回的 sync_state");
    run->add_option("--remote-game", request.remoteGame, "确认关联的远端作品 ID，或 new 新建独立作品");
    auto* load = sync->add_subcommand("import", "导入远端作品或恢复已移出的作品，接收版本和会话");
    load->add_option("--remote-game", request.remoteGame)->required();
    load->add_option("--sync-state", request.expectedState, "确认时核对预览返回的 sync_state");
    auto* merge = sync->add_subcommand("merge", "合并 Git 目标中重复作品的时长统计，保留原始版本");
    merge->add_option("--source-game", request.mergeSource)->required();
    merge->add_option("--target-game", request.remoteGame)->required();
    auto* undo = sync->add_subcommand("unmerge", "撤销指定的 Git 作品合并记录");
    undo->add_option("--merge-id", request.undoMerge)->required();
    auto* batch = sync->add_subcommand("batch", "依次同步指定目标，失败互不影响");
    for (auto* sub : {run, batch})
    {
        sub->add_option("--modules,--scope", request.modules,
                        "sessions 游戏时间、saves 存档或 both，默认采用目标策略");
        sub->add_option("--selection", request.selection, "all 全部、unlinked 未同步或 changed 已修改");
        sub->add_option("--game", request.games, "指定作品 ID，可重复");
        sub->add_option("--collection", request.collection, "本机分类 ID 或 favorites");
        sub->add_option("--edition", request.edition, "指定本机版本 ID");
    }
    auto* retry = sync->add_subcommand("retry", "重试已到期的普通同步任务");
    auto* push = sync->add_subcommand("push-game", "上传已确认存档规则的安装目录，不适用于 Git");
    push->add_option("--exclude", request.exclude, "附加排除规则，可重复");
    push->add_option("--sync-state", request.expectedState, "确认时核对预览返回的 sync_state");
    auto* pull = sync->add_subcommand("pull-game", "复核并导出本体到新目录，不启动");
    pull->add_option("--batch", request.gameBatch)->required();
    pull->add_option("--directory", options->output)->required();
    auto* download = sync->add_subcommand("download", "从目标取回单份快照到本机时间线");
#ifdef _WIN32
    auto* restore = sync->add_subcommand("restore-game", "复核批次差异并原地恢复已关联的本体");
    restore->add_option("--batch", request.gameBatch)->required();
    restore->add_option("--exclude", request.exclude, "保留相对路径或名称，可重复");
    restore->add_flag("--prune", request.pruneGame, "同时移除批次中没有的未保护文件");
    restore->add_option("--sync-state", request.expectedState, "确认时核对预览标识");
    auto* progress = sync->add_subcommand("progress", "启动前比较已关联的存档，确认后备份并恢复选定路线");
    progress->add_option("--id", request.tag, "预览中可选择的快照 ID");
    progress->add_option("--sync-state", request.expectedState, "确认时必须指定本次预览返回的 sync_state");
#endif
    download->add_option("--sync-state", request.expectedState, "确认时核对预览返回的 sync_state");
    download->add_option("--id", request.tag, "快照 ID")->required();
    for (auto* sub : sync->get_subcommands(nullptr))
    {
        if (sub == batch || sub == retry)
        {
            sub->add_option("--remote", options->names, "目标名，可重复")->required(sub == batch);
        }
        else
        {
            sub->add_option("--remote", request.remote, "目标名称")
                ->required(sub != status && sub->get_name() != "progress");
        }
        if (sub != status && sub != check && sub != inspect && sub != libraryList)
        {
            if (sub != retry && sub != pull && sub != merge && sub != undo && sub != load && sub != clean &&
                sub != library)
            {
                sub->add_option("--installation", request.installation)->required(sub != run && sub != batch);
                if (sub != batch && sub->get_name() != "progress" && sub->get_name() != "restore-game")
                {
                    sub->add_option("--remote-edition", request.remoteEdition, "另一设备创建的远端版本 ID");
                }
            }
            auto* preview = sub->add_flag("--dry-run", request.preview);
            sub->add_flag("--yes", request.confirmed)->excludes(preview);
        }
        BindCommand(sub, options, command);
    }
}
} // namespace atri::cli
