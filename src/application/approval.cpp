#include "application/automation_internal.hpp"
#include "application/save_internal.hpp"
#include "application/steam_manifest.hpp"
#include "application/sync_internal.hpp"

#include <algorithm>

namespace atri::automation
{
namespace
{
namespace fs = std::filesystem;

void Inside(const Identity& user, const fs::path& path)
{
    const auto root = FromUtf8(user.scope.value("root", ""));
    if (root.empty() || !path.is_absolute() || !save::Contains(root, path))
    {
        Deny();
    }
    CheckPath(path);
    if (!save::Contains(root, fs::weakly_canonical(path)))
    {
        Deny();
    }
}

void CheckSteamRoot(const Identity& user, const fs::path& program)
{
    // 授权单个游戏目录不包含上两级目录里的清单。
    const auto folder = steam::GameFolder(fs::weakly_canonical(program));
    if (!folder.empty())
    {
        Inside(user, folder.parent_path().parent_path());
    }
}

void CheckRoots(const Identity& user, const Json& preview)
{
    for (const auto& root : preview.at("resolved"))
    {
        if (root.at("kind") == "registry")
        {
            Deny();
        }
        Inside(user, FromUtf8(root.at("location")));
    }
}

void Fresh(Database& db, const Identity& user)
{
    auto current = db.Prepare("SELECT 1 FROM grants WHERE id=? AND revoked=0 AND expires>unixepoch()");
    current.Bind(1, user.actor);
    if (!current.Step())
    {
        Deny();
    }
}

Json Issue(Database& db, const Identity& user, const Request& request, const std::string& hash, Json preview)
{
    const auto id = NewId();
    Json review;
    review["arguments"] = request.arguments;
    review["preview"] = preview;
    const std::string state = user.scope.at("preapprove") ? "approved" : "pending";
    auto add = db.Prepare("INSERT INTO approvals(id,actor,operation,fingerprint,preview,expires,state) "
                          "SELECT ?,id,?,?,?,min(expires,unixepoch()+600),? FROM grants WHERE id=? "
                          "AND revoked=0 AND expires>unixepoch() RETURNING expires");
    add.Bind(1, id);
    add.Bind(2, request.operation);
    add.Bind(3, hash);
    add.Bind(4, review.dump());
    add.Bind(5, state);
    add.Bind(6, user.actor);
    if (!add.Step())
    {
        Deny();
    }
    preview["plan_id"] = id;
    preview["expires"] = add.Number(0);
    preview["approval_state"] = state;
    return preview;
}

void Consume(Database& db, const Identity& user, const Request& request, const std::string& hash)
{
    Transaction tx(db);
    Fresh(db, user);
    auto plan = db.Prepare("SELECT fingerprint,state,expires>unixepoch() FROM approvals "
                           "WHERE id=? AND actor=? AND operation=?");
    plan.Bind(1, request.approval);
    plan.Bind(2, user.actor);
    plan.Bind(3, request.operation);
    if (!plan.Step() || plan.Text(1) == "pending")
    {
        throw Error(6, "CONFIRMATION_REQUIRED", "请由档案所有者独立审批预览");
    }
    if (!plan.Number(2) || plan.Text(0) != hash || plan.Text(1) != "approved")
    {
        throw Error(7, "PLAN_CHANGED", "审批已失效或预览内容发生变化，请重新预览");
    }
    auto used = db.Prepare("UPDATE approvals SET state='used',preview='{}' WHERE id=?");
    used.Bind(1, request.approval);
    used.Step();
    tx.Commit();
}

template <class T> T Value(Result<T> result)
{
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    return std::get<T>(std::move(result));
}
} // namespace

[[noreturn]] void Deny()
{
    throw Error(5, "PERMISSION_DENIED", "操作或对象不在授权范围内");
}

void CheckScope(const Library& library, const Identity& user, const Request& request)
{
    if (user.Owner())
    {
        return;
    }
    const auto& op = request.operation;
    const auto& args = request.arguments;
    const auto game = user.scope.value("game", "");
    if (!game.empty() && ((op.starts_with("game.") || op.starts_with("metadata.")) && args.contains("id") &&
                          args.at("id") != game))
    {
        Deny();
    }
    // 清单可列出授权目录以外的库。只有本机所有者可主动扩大本次扫描范围。
    if ((op == "library.scan" && args.value("all_steam_libraries", false)) || args.value("reveal", false) ||
        (op == "stats.storage" && args.value("scan", false)) ||
        (op == "stats.transfers" && (user.actor == "reader" || !args.contains("remote") || !game.empty())) ||
        ((op.starts_with("stats.") || op == "collection.list") && !game.empty() && !args.contains("game")))
    {
        Deny();
    }
    if (!game.empty() && args.contains("game") && args.at("game") != game)
    {
        Deny();
    }
    if ((op == "game.update" || op == "game.install" || op == "game.remove" || op == "game.launch" ||
         op == "game.unlink" || op == "metadata.bind" || op == "metadata.refresh") &&
        !args.contains("if_revision"))
    {
        throw Error(2, "REVISION_REQUIRED", "助手修改作品须指定当前修订");
    }
    // clang-format off
    static constexpr const char* paths[] =
    {
        "executable", "root", "file"
    };
    // clang-format on
    for (const auto key : paths)
    {
        if (args.contains(key))
        {
            const auto path = FromUtf8(args.at(key));
            Inside(user, path);
            // 快捷方式可能指向授权目录外，助手只扫描目录。
            if (op == "library.scan" && !fs::is_directory(path))
            {
                Deny();
            }
        }
    }
    // 已有助手授权和审批仅覆盖单个安装实例，不得扩大到整个档案。
    if ((op == "game.launch" || op == "sync.run") &&
        (!args.contains("installation") || args.at("installation") == ""))
    {
        Deny();
    }
    if (op == "sync.run" && (args.contains("selection") || args.contains("game") ||
                             args.contains("collection") || args.contains("edition")))
    {
        Deny();
    }
    if ((op == "game.add" || op == "game.install") && args.contains("executable") &&
        args.contains("steam_app_id"))
    {
        CheckSteamRoot(user, FromUtf8(args.at("executable")));
    }
    if (user.actor == "reader")
    {
        return;
    }
    auto db = storage::OpenLibrary(library.File(), Access::Read);
    Fresh(db, user);
    if (args.contains("remote"))
    {
        if (args.at("remote") != user.scope.at("remote") ||
            sync::Target(db, args.at("remote")).at("id") != user.scope.at("remote_id"))
        {
            Deny();
        }
    }
    if (args.contains("installation"))
    {
        const auto local = save::Load(db, library.File(), args.at("installation"), false);
        if (!game.empty() && game != local.game)
        {
            Deny();
        }
        if (user.scope.at("root") != "")
        {
            if (op == "game.launch" || op == "game.unlink" || op == "rule.detect" || op == "rule.observe")
            {
                Inside(user, local.executable);
            }
            if (!local.steam.empty() && (op == "game.launch" || op == "game.relocate"))
            {
                CheckSteamRoot(user,
                               op == "game.launch" ? local.executable : FromUtf8(args.at("executable")));
            }
            if ((op.starts_with("save.") && op != "save.list") || op == "rule.show" || op == "rule.detect")
            {
                CheckRoots(user, Value(Saves(library.File()).Rules(local.installation)));
            }
        }
    }
    if (!game.empty() && (op == "save.update" || op == "session.update"))
    {
        auto row = db.Prepare(
            op == "save.update"
                ? "SELECT e.game_id FROM snapshots s JOIN editions e ON s.edition_id=e.id WHERE s.id=?"
                : "SELECT e.game_id FROM sessions s JOIN editions e ON s.edition_id=e.id WHERE s.id=?");
        row.Bind(1, args.at("id").get<std::string>());
        if (!row.Step() || row.Text(0) != game)
        {
            Deny();
        }
    }
}

void Filter(const Identity& user, const std::string& op, Json& data)
{
    if (user.Owner())
    {
        return;
    }
    const auto game = user.scope.value("game", "");
    if (data.is_array() && !game.empty() &&
        (op == "game.list" || op == "game.search" || op == "session.list" || op == "session.programs"))
    {
        const auto key = op.starts_with("game.") ? "id" : "game_id";
        data.erase(std::remove_if(data.begin(), data.end(),
                                  [&](const Json& row)
                                  {
                                      return row.at(key) != game;
                                  }),
                   data.end());
    }
    if (op == "library.scan")
    {
        data.erase("steam_libraries");
        if (!game.empty())
        {
            for (auto& row : data.at("candidates"))
            {
                row.erase("matching_games");
                row.erase("installation_id");
                row.erase("steam_games");
                row.erase("steam_installations");
            }
        }
    }
    if (op == "doctor.run")
    {
        data.erase("device_id");
    }
    if (!game.empty() && (op == "sync.inspect" || (op == "doctor.run" && data.contains("remote"))))
    {
        // 目标级汇总可能混入其他作品的版本、设备和快照，按作品授权时只显示连通状态。
        auto& status = op == "sync.inspect" ? data : data.at("remote");
        Json summary;
        summary["repository_id"] = status.at("repository_id");
        status = std::move(summary);
    }
    if (!game.empty() && (op == "sync.run" || op == "sync.download"))
    {
        data.erase("candidates");
        data.erase("items");
        data.erase("conflicts");
        if (!data.contains("archive"))
        {
            data["archive"]["snapshots"] = Json::array();
        }
        auto& archive = data.at("archive");
        auto& list = archive.at("snapshots");
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const Json& item)
                                  {
                                      return item.at("edition_id") != data.at("remote_edition");
                                  }),
                   list.end());
        Json visible;
        visible["snapshots"] = std::move(list);
        archive = std::move(visible);
    }
    const auto& granted = user.scope.at("operations");
    if (op == "screenshot.list" && std::ranges::find(granted, "save.list") == granted.end())
    {
        for (auto& item : data.at("items"))
        {
            item.erase("snapshot");
            item.erase("snapshot_available");
        }
    }
    if (op == "save.list")
    {
        const auto target = user.scope.value("remote_id", "");
        const bool pictures = std::ranges::find(granted, "screenshot.list") != granted.end();
        for (auto& item : data)
        {
            if (!pictures)
            {
                item.erase("screenshots");
            }
            // 本机保留标志是跨目标汇总，不能泄露未获授权的远端删除。
            item.erase("remote_deleted");
            auto& results = item.at("sync");
            results.erase(std::remove_if(results.begin(), results.end(),
                                         [&](const Json& row)
                                         {
                                             return row.at("remote_id") != target;
                                         }),
                          results.end());
        }
    }
    if (op == "session.programs")
    {
        for (auto& item : data)
        {
            item.erase("executable");
        }
    }
    if (op == "remote.list")
    {
        auto summaries = Json::array();
        for (const auto& target : data)
        {
            if (user.scope.contains("remote_id") && user.scope.at("remote_id") != target.at("id"))
            {
                continue;
            }
            Json summary;
            // clang-format off
            static constexpr const char* summaryKeys[] =
            {
                "id", "name", "kind", "keep"
            };
            // clang-format on
            for (const auto key : summaryKeys)
            {
                summary[key] = target.at(key);
            }
            summaries.push_back(std::move(summary));
        }
        data = std::move(summaries);
    }
    if (op.starts_with("game.") && op != "game.launch" && op != "game.developers")
    {
        auto strip = [](Json& item)
        {
            for (auto& edition : item.at("editions"))
            {
                for (auto& installation : edition.at("installations"))
                {
                    installation.erase("executable");
                }
            }
        };
        if (data.is_array())
        {
            for (auto& item : data)
            {
                strip(item);
            }
        }
        else
        {
            strip(data);
        }
    }
}

Json Approved(const Library& library, const Identity& user, const Request& request, const Handler& handler)
{
    const auto& op = request.operation;
    const auto& args = request.arguments;
    const bool dry = args.value("dry_run", false);
    if (!dry && (!args.value("yes", false) || request.approval.empty()))
    {
        throw Error(6, "CONFIRMATION_REQUIRED", "请先预览并使用独立批准的计划 ID");
    }
    auto inputs = args;
    inputs.erase("yes");
    inputs.erase("plan");
    inputs["dry_run"] = true;
    auto preview = handler(inputs);
    if (op == "rule.import")
    {
        CheckRoots(user, preview);
        if (user.scope.at("preapprove") &&
            !preview.at("rules").value("compatible_editions", Json::array()).empty())
        {
            throw Error(5, "PERMISSION_DENIED", "共享其他版本的快照需要独立审批");
        }
    }

    auto db = storage::OpenLibrary(library.File(), Access::Write);
    const auto game = storage::Find(db, user.scope.at("game"));
    Json binding;
    binding["game_revision"] = game.revision;
    binding["scope"] = user.scope;
    binding["inputs"] = inputs;
    binding["preview"] = preview;
    binding["profile"] = storage::PathKey(fs::canonical(library.File()));
    if (op == "game.launch" || op == "game.relocate")
    {
        const auto path = op == "game.launch" ? preview.at("executable") : inputs.at("executable");
        binding["program"] = HashFile(FromUtf8(path)).digest;
    }
    if (op.starts_with("sync."))
    {
        binding["preview"].erase("transfer");
    }
    if (args.contains("plan") && args.at("plan") != preview.at("plan"))
    {
        throw Error(7, "PLAN_CHANGED", "存档内容已变化，请重新预览");
    }
    const auto hash = Digest(binding.dump());
    if (dry)
    {
        return Issue(db, user, request, hash, std::move(preview));
    }
    Consume(db, user, request, hash);

    // 直接提交刚复核过的内容，避免再次读取已被替换的规则文件或网络资料。
    if (op == "rule.import")
    {
        return Value(
            Saves(library.File())
                .Configure(args.at("installation"), preview.at("rules"), game.revision, false, true));
    }
    if (op == "metadata.bind" || op == "metadata.refresh")
    {
        Subjects subjects;
        for (const auto& item : preview.at("candidates"))
        {
            subjects.emplace_back(item.at("source").get<std::string>(),
                                  item.at("external_id").get<std::string>(), item.at("fields").get<Fields>());
        }
        const auto updated = Value(library.ApplySubjects(game.id, subjects, game.revision, true));
        Json result;
        result["game_id"] = game.id;
        result["revision"] = updated.revision;
        return result;
    }
    if (op.starts_with("sync."))
    {
        SyncRequest sync;
        sync.remote = args.at("remote").get<std::string>();
        sync.installation = args.at("installation").get<std::string>();
        sync.modules = args.value("modules", "");
        sync.remoteEdition = args.value("remote_edition", "");
        sync.remoteGame = args.value("remote_game", "");
        sync.tag = args.value("id", "");
        sync.expectedState = preview.at("sync_state").get<std::string>();
        sync.expectedTarget = user.scope.at("remote_id").get<std::string>();
        sync.confirmed = true;
        return Value(Sync(library.File()).Run(sync));
    }
    auto confirmed = args;
    if (preview.contains("plan"))
    {
        confirmed["plan"] = preview.at("plan");
    }
    return handler(confirmed);
}
} // namespace atri::automation
