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
}
} // namespace atri::cli
