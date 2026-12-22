#include "application/saves.hpp"
#include "commands.hpp"
#include "core/path.hpp"

#include <fstream>

namespace atri::cli
{
namespace
{
struct Rules
{
    std::string installation, file;
    std::int64_t revision = 0;
    bool preview = false, confirmed = false;

    Json Run(const Library& library, const std::string& action) const
    {
        const Saves saves(library.File());
        if (action == "observe" && file.empty())
        {
            return Unwrap(saves.Observe(installation));
        }
        if (action == "import" || action == "observe")
        {
            const auto path = FromUtf8(file);
            if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > 1024 * 1024)
            {
                throw Error(2, "INVALID_RULE_FILE", "请选择不超过 1 MiB 的规则或采样 JSON 文件");
            }
            std::ifstream stream(path, std::ios::binary);
            const auto rules = Json::parse(stream, nullptr, false);
            if (!rules.is_object())
            {
                throw Error(11, "INVALID_DOCUMENT", "无法解析规则或采样 JSON 文件");
            }
            if (action == "observe")
            {
                const auto& sample = rules.contains("data") ? rules.at("data") : rules;
                if (!sample.contains("observation") || !sample.at("observation").is_object())
                {
                    throw Error(2, "INVALID_OBSERVATION", "请指定首次采样的 JSON 结果");
                }
                return Unwrap(saves.Observe(installation, sample.at("observation")));
            }
            return Unwrap(saves.Configure(installation, rules, revision, preview, confirmed));
        }
        if (action == "export")
        {
            return Unwrap(saves.ExportRules(installation));
        }
        return Unwrap(saves.Rules(installation, action == "detect"));
    }
};
struct Snapshots
{
    RestoreRequest request;
    Removal removal;
    std::string installation, id, from, directory;
    std::optional<std::string> name, note;
    std::int64_t revision = 0;
    bool lock = false, unlock = false;

    Json Run(const Library& library, const std::string& action) const
    {
        const Saves saves(library.File());
        if (action == "list")
        {
            return Unwrap(saves.List(installation));
        }
        if (action == "restore" || action == "recover")
        {
            auto options = request;
            options.installation = installation;
            options.snapshot = id;
            return Unwrap(saves.Restore(options));
        }
        if (action == "backup")
        {
            if (request.preview)
            {
                return Unwrap(saves.PreviewBackup(installation));
            }
            return Unwrap(saves.Backup(installation, name.value_or("")));
        }
        if (action == "diff")
        {
            return Unwrap(saves.Compare(installation, from, id));
        }
        if (action == "export")
        {
            return Unwrap(saves.Export(id, FromUtf8(directory)));
        }
        if (action == "remove")
        {
            return Unwrap(saves.Remove(id, revision, removal));
        }
        Json changes;
        if (name)
        {
            changes["name"] = *name;
        }
        if (note)
        {
            changes["note"] = *note;
        }
        if (lock || unlock)
        {
            changes["locked"] = lock;
        }
        return Unwrap(saves.Edit(id, revision, changes));
    }
};
} // namespace

void RegisterSaves(CLI::App& app, Command& command)
{
    const auto rules = std::make_shared<Rules>();
    auto* group = app.add_subcommand("rule", "检测和管理存档位置")->require_subcommand(1, 1);
    group->add_subcommand("detect", "列出可能的存档位置，不确认任何路径");
    AddOperation(group, "observe")->add_option("--file", rules->file, "运行前保存的采样 JSON");
    group->add_subcommand("show", "查看已确认规则和实际位置");
    group->add_subcommand("export", "输出使用根变量的可交换 JSON 规则");
    auto* load = group->add_subcommand("import", "预览或确认规则");
    load->add_option("--file", rules->file)->required();
    load->add_option("--if-revision", rules->revision, "作品修订")->required()->check(CLI::PositiveNumber);
    auto* dry = load->add_flag("--dry-run", rules->preview);
    load->add_flag("--yes", rules->confirmed)->excludes(dry);
    for (auto* sub : group->get_subcommands(nullptr))
    {
        sub->add_option("--installation", rules->installation)->required();
        BindCommand(sub, rules, command);
    }
    const auto args = std::make_shared<Snapshots>();
    auto* save = app.add_subcommand("save", "本地存档快照")->require_subcommand(1, 1);
    auto* backup = save->add_subcommand("backup", "备份已确认的存档范围，内容不变时复用快照");
    backup->add_option("--name", args->name);
    backup->add_flag("--dry-run", args->request.preview, "按存档根预览包含、排除的文件和总大小");
    auto* list = AddOperation(save, "list");
    auto* diff = save->add_subcommand("diff", "比较本机内容或指定快照与目标快照");
    diff->add_option("--from", args->from);
    auto* output = save->add_subcommand("export", "将指定快照导出到新目录");
    output->add_option("--directory", args->directory)->required();
    auto* edit = save->add_subcommand("update", "编辑快照说明或锁定状态");
    auto* remove = save->add_subcommand("remove", "移除时间线中的快照，保留实际存档和共享内容对象");
    remove->add_option("--if-revision", args->revision, "快照修订")->required()->check(CLI::PositiveNumber);
    auto* dryRemove = remove->add_flag("--dry-run", args->removal.preview);
    remove->add_flag("--yes", args->removal.confirmed)->excludes(dryRemove);
    remove->add_flag("--propagate", args->removal.propagate, "下次同步时向允许上传快照的目标传递删除");
    edit->add_option("--if-revision", args->revision)->required()->check(CLI::PositiveNumber);
    edit->add_option("--name", args->name);
    edit->add_option("--note", args->note);
    auto* locked = edit->add_flag("--lock", args->lock);
    edit->add_flag("--unlock", args->unlock)->excludes(locked);
    CLI::App* restore = nullptr;
    CLI::App* recover = nullptr;
#ifdef _WIN32
    // 恢复和续办都需确认游戏进程已经退出，当前只有 Windows 能核实。
    restore = save->add_subcommand("restore", "按快照预览和恢复本机进度");
    restore->add_flag("--allow-steam", args->request.allowSteam, "核对云存档后允许手动恢复");
    recover = save->add_subcommand("recover", "续办或回滚中断的恢复");
    recover->add_option("--mode", args->request.recovery, "resume / rollback")->required();
#endif
    for (auto* sub : save->get_subcommands(nullptr))
    {
        if (sub != edit && sub != output && sub != remove)
        {
            sub->add_option("--installation", args->installation)->required();
        }
        if (sub == restore || sub == recover)
        {
            auto* preview = sub->add_flag("--dry-run", args->request.preview);
            sub->add_flag("--yes", args->request.confirmed)->excludes(preview);
            sub->add_option("--plan", args->request.plan, "预览中的 plan");
        }
        if (sub != backup && sub != list && sub != recover)
        {
            sub->add_option("--id", args->id, "快照 ID")->required();
        }
        BindCommand(sub, args, command);
    }
}
} // namespace atri::cli
