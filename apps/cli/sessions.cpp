#include "application/sessions.hpp"
#include "commands.hpp"
#include "core/path.hpp"

namespace atri::cli
{
namespace
{
Json Describe(const Session& session)
{
    Json value;
    value["id"] = session.id;
    value["game_id"] = session.game_id;
    value["edition_id"] = session.edition_id;
    value["device_id"] = session.device_id;
    value["installation_id"] =
        session.installation_id.empty() ? Json(nullptr) : Json(session.installation_id);
    value["started_at"] = session.started_at;
    value["checked_at"] = session.checked_at;
    value["seconds"] = session.seconds;
    value["state"] = session.state;
    value["revision"] = session.revision;
    return value;
}
struct Options
{
    std::string game, installation, id;
    std::vector<std::string> executables;
    std::int64_t revision = 0, seconds = 0;
    bool reset = false;
    Removal removal;
    Json Run(const Library& library, const std::string& action) const
    {
        Playtime time(library.File());
        auto result = Json::array();
        if (action == "list")
        {
            for (const auto& session : Unwrap(time.List(game)))
            {
                result.push_back(Describe(session));
            }
            return result;
        }
        if (action == "update")
        {
            return Describe(Unwrap(time.Edit(id, revision, seconds)));
        }
        if (action == "remove")
        {
            auto impact = Describe(Unwrap(time.Remove(id, revision, removal)));
            impact["dry_run"] = removal.preview;
            impact["propagate"] = removal.propagate;
            impact["files_deleted"] = 0;
            return impact;
        }
        std::vector<std::filesystem::path> paths;
        for (const auto& name : executables)
        {
            paths.push_back(FromUtf8(name));
        }
        if (action == "track" && paths.empty() && !reset)
        {
            throw Error(2, "INVALID_ARGUMENT", "请提供计时程序或显式选择 --reset");
        }
        const auto targets = action == "track" ? Unwrap(time.SetPrograms(game, installation, paths, revision))
                                               : Unwrap(time.Programs());
        for (const auto& target : targets)
        {
            if (!game.empty() && target.game_id != game)
            {
                continue;
            }
            Json value;
            value["game_id"] = target.game_id;
            value["edition_id"] = target.edition_id;
            value["installation_id"] = target.installation_id;
            value["executable"] = target.executable;
            result.push_back(std::move(value));
        }
        return result;
    }
};
} // namespace
void RegisterSessions(CLI::App& app, Command& command)
{
    const auto args = std::make_shared<Options>();
    auto* group = app.add_subcommand("session", "计时程序与游玩记录")->require_subcommand(1, 1);
    AddOperation(group, "list")->add_option("--game", args->game);
    group->add_subcommand("programs", "查看追踪的程序")->add_option("--game", args->game);
    auto* track = group->add_subcommand("track", "用实际游戏进程代替启动器计时");
    track->add_option("--game", args->game)->required();
    track->add_option("--installation", args->installation)->required();
    track->add_option("--if-revision", args->revision)->required()->check(CLI::PositiveNumber);
    auto* files = track->add_option("--executable", args->executables, "实际游戏程序，可重复");
    track->add_flag("--reset", args->reset, "恢复跟踪登记程序")->excludes(files);
    auto* update = group->add_subcommand("update", "修正已结束会话的时长");
    update->add_option("--seconds", args->seconds)->required()->check(CLI::NonNegativeNumber);
    auto* remove = group->add_subcommand("remove", "逻辑删除会话");
    auto* preview = remove->add_flag("--dry-run", args->removal.preview);
    remove->add_flag("--yes", args->removal.confirmed)->excludes(preview);
    remove->add_flag("--propagate", args->removal.propagate, "下次同步时向允许上传会话的目标传递删除");
    for (auto* sub : group->get_subcommands(nullptr))
    {
        if (sub == update || sub == remove)
        {
            sub->add_option("--id", args->id)->required();
            sub->add_option("--if-revision", args->revision)->required()->check(CLI::PositiveNumber);
        }
        BindCommand(sub, args, command);
    }
}
} // namespace atri::cli
