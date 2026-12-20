#include "application/sync.hpp"
#include "commands.hpp"

namespace atri::cli
{
namespace
{
struct RemoteOptions
{
    std::string name, url;
    int keep = 3;
    bool confirmed = false;
    Json Run(const Library& library, const std::string& action) const
    {
        const Sync service(library.File());
        if (action == "list")
        {
            return Unwrap(service.List());
        }
        if (action == "remove")
        {
            return Unwrap(service.Remove(name, confirmed));
        }
        return Unwrap(service.Add(name, url, keep, confirmed));
    }
};

struct SyncOptions
{
    SyncRequest request;
    Json Run(const Library& library, const std::string& action) const
    {
        const Sync service(library.File());
        if (action == "inspect")
        {
            return Unwrap(service.Inspect(request.remote));
        }
        if (action == "download" && request.tag.empty())
        {
            throw Error(2, "INVALID_IDENTIFIER", "缺少快照 ID");
        }
        return Unwrap(service.Run(request));
    }
};
} // namespace

void RegisterSync(CLI::App& app, Command& command)
{
    auto* group = app.add_subcommand("remote", "管理独立的私人同步目标")->require_subcommand(1, 1);
    auto options = std::make_shared<RemoteOptions>();
    auto* list = group->add_subcommand("list", "列出本地同步目标及版本映射");
    auto* add = group->add_subcommand("add", "登记私人 Git 数据仓库");
    group->add_subcommand("remove", "解除本地关联，保留远端数据");
    add->add_option("--url", options->url, "裸仓库绝对路径、HTTPS 或 SSH 地址")->required();
    add->add_option("--keep", options->keep, "每个版本保留的普通快照数量")->check(CLI::Range(1, 10000));
    for (auto* sub : group->get_subcommands(nullptr))
    {
        if (sub != list)
        {
            sub->add_option("--name", options->name)->required();
            sub->add_flag("--yes", options->confirmed);
        }
        BindCommand(sub, options, command);
    }
    auto* sync = app.add_subcommand("sync", "按版本同步会话与快照")->require_subcommand(1, 1);
    auto args = std::make_shared<SyncOptions>();
    auto& request = args->request;
    auto* inspect = sync->add_subcommand("inspect", "检查目标版本、可达对象、快照和异常标签");
    sync->add_subcommand("run", "双向合并已结束会话和快照，不覆盖本机进度");
    auto* download = sync->add_subcommand("download", "从单个快照标签取回到本机时间线");
    download->add_option("--id", request.tag, "快照 ID")->required();
    for (auto* sub : sync->get_subcommands(nullptr))
    {
        sub->add_option("--remote", request.remote, "目标名称")->required();
        if (sub != inspect)
        {
            sub->add_option("--installation", request.installation)->required();
            sub->add_option("--remote-edition", request.remoteEdition, "另一设备创建的远端版本 ID");
            auto* preview = sub->add_flag("--dry-run", request.preview);
            sub->add_flag("--yes", request.confirmed)->excludes(preview);
        }
        BindCommand(sub, args, command);
    }
}
} // namespace atri::cli
