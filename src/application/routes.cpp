#include "application/sync_internal.hpp"

#include <algorithm>

namespace atri
{
namespace sync
{
Index CollectionGames(Database& db, const std::string& collection, const std::vector<std::string>& exclude)
{
    auto category = db.Prepare("SELECT 1 FROM collections WHERE id=?");
    category.Bind(1, collection);
    if (!category.Step())
    {
        throw Error(3, "COLLECTION_NOT_FOUND", "未找到该本机分类");
    }
    // 在构造预览前排除隐私和已移除作品，不向调用者泄露它们的标题、ID 或数量。
    auto rows = db.Prepare(
        "SELECT g.id,g.title FROM collection_members m JOIN accessible_games g ON g.id=m.game_id "
        "WHERE m.collection_id=? AND g.deleted_at IS NULL AND g.hidden=0 AND g.id NOT IN private_ids "
        "AND g.id NOT IN (SELECT value FROM json_each(?))");
    rows.Bind(1, collection);
    rows.Bind(2, Json(exclude).dump());
    Index selected;
    while (rows.Step())
    {
        Require(Identifier(rows.Text(0)));
        selected.emplace(rows.Text(0), rows.Text(1));
    }
    return selected;
}

namespace
{
Index Selected(Database& db, const RouteChange& request)
{
    if (!request.collection.empty())
    {
        return CollectionGames(db, request.collection, request.exclude);
    }
    auto rows = db.Prepare(R"sql(
        SELECT id,title FROM accessible_games WHERE hidden=0 AND deleted_at IS NULL AND id NOT IN private_ids
        AND id IN (SELECT value FROM json_each(?)) AND id NOT IN (SELECT value FROM json_each(?))
    )sql");
    rows.Bind(1, Json(request.games).dump());
    rows.Bind(2, Json(request.exclude).dump());
    Index games;
    while (rows.Step())
    {
        games.emplace(rows.Text(0), rows.Text(1));
    }
    return games;
}

Json Limits(Database& db, const std::string& remote, const std::string& game)
{
    auto row = db.Prepare("SELECT direction,scope,trigger FROM sync_routes WHERE remote_id=? AND game_id=?");
    row.Bind(1, remote);
    row.Bind(2, game);
    const bool found = row.Step();
    Json limits;
    limits["direction"] = found ? row.Text(0) : "both";
    limits["scope"] = found ? row.Text(1) : "both";
    limits["trigger"] = found ? row.Text(2) : "inherit";
    return limits;
}

Json Effective(const Json& options, const Json& limits)
{
    // 作品只能收窄目标授权。方向或类型没有交集时停用，不能回退到双向同步。
    Json result;
    for (const auto key : {"direction", "scope"})
    {
        const auto& base = options.at(key);
        const auto& limit = limits.at(key);
        result[key] = base == "both" ? limit : base;
        if (limit != "both" && limit != result.at(key))
        {
            result["direction"] = "disabled";
        }
    }
    result["trigger"] = limits.at("trigger") == "manual" ? limits.at("trigger") : options.at("trigger");
    return result;
}

void StoreLimits(Database& db, const std::string& remote, const Json& item)
{
    const auto game = item.at("game_id").get<std::string>();
    const auto& limits = item.at("after");
    auto write = db.Prepare(R"sql(
        INSERT INTO sync_routes(remote_id,game_id,direction,scope,trigger) VALUES(?,?,?,?,?)
        ON CONFLICT(remote_id,game_id) DO UPDATE SET direction=excluded.direction,
            scope=excluded.scope,trigger=excluded.trigger
    )sql");
    write.Bind(1, remote);
    write.Bind(2, game);
    write.Bind(3, limits.at("direction").get<std::string>());
    write.Bind(4, limits.at("scope").get<std::string>());
    write.Bind(5, limits.at("trigger").get<std::string>());
    write.Step();
    // 撤销此作品所有安装实例的自动任务，避免放宽设置后重放原先的传输。
    auto pause = db.Prepare(R"sql(
        UPDATE transfers SET automatic=0 WHERE remote_id=? AND installation_id IN
        (SELECT i.id FROM installations i JOIN editions e ON i.edition_id=e.id WHERE e.game_id=?)
    )sql");
    pause.Bind(1, remote);
    pause.Bind(2, game);
    pause.Step();
}
} // namespace

Json RoutePolicy(Database& db, const std::string& remote, const std::string& game, const Json& options)
{
    return Effective(options, Limits(db, remote, game));
}
} // namespace sync

Result<Sync::Json> Sync::Route(const RouteChange& request) const
{
    using namespace sync;
    if (request.collection.empty() == request.games.empty() ||
        !std::ranges::all_of(request.games, Identifier) ||
        !std::ranges::all_of(request.exclude, Identifier) ||
        (!request.trigger.empty() && request.trigger != "manual" && request.trigger != "inherit"))
    {
        return Error(2, "INVALID_ARGUMENT", "请选择作品或一个本机分类，触发方式只能跟随目标或仅手动");
    }
    if (request.confirmed == request.preview || (request.confirmed && request.expectedState.empty()))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先预览，再提供 route_state 并确认作品同步策略");
    }
    const auto mode = request.preview ? Access::Read : Access::Write;
    return save::Apply(file_, mode,
                       [&](Database& db)
                       {
                           CheckPolicy(request.direction.empty() ? "both" : request.direction,
                                       request.scope.empty() ? "both" : request.scope, "normal");
                           Transaction tx(db, mode);
                           const auto target = Target(db, request.remote);
                           if (target.at("kind") == "git")
                           {
                               throw Error(2, "UNSUPPORTED_OPERATION", "作品同步策略仅适用于标准存储目标");
                           }
                           const auto id = target.at("id").get<std::string>();
                           const auto& options = target.at("options");
                           Json result;
                           result["remote"] = request.remote;
                           result["policy_state"] = target.at("policy_state");
                           result["collection"] = request.collection;
                           auto& items = result["items"] = Json::array();
                           std::size_t changed = 0;
                           // 分类仅用于选出待审核的作品。后续调整成员关系不能授予新的联网权限。
                           for (const auto& [game, title] : Selected(db, request))
                           {
                               auto& item = items.emplace_back();
                               item["game_id"] = game;
                               item["title"] = title;
                               auto limits = Limits(db, id, game);
                               item["before"] = limits;
                               item["effective_before"] = Effective(options, limits);
                               if (!request.direction.empty())
                               {
                                   limits["direction"] = request.direction;
                               }
                               if (!request.scope.empty())
                               {
                                   limits["scope"] = request.scope;
                               }
                               if (!request.trigger.empty())
                               {
                                   limits["trigger"] = request.trigger;
                               }
                               item["after"] = limits;
                               item["effective_after"] = Effective(options, limits);
                               changed += limits != item.at("before");
                           }
                           result["changed"] = changed;
                           const auto state = Digest(result.dump());
                           result["route_state"] = state;
                           result["dry_run"] = request.preview;
                           if (request.preview)
                           {
                               tx.Commit();
                               return result;
                           }
                           if (state != request.expectedState)
                           {
                               throw Error(7, "PLAN_CHANGED", "作品、分类成员或同步策略已变化，请重新预览");
                           }
                           save::ScopeLock lock(file_, "remote-" + id);
                           for (const auto& item : items)
                           {
                               if (item.at("before") != item.at("after"))
                               {
                                   StoreLimits(db, id, item);
                               }
                           }
                           tx.Commit();
                           return result;
                       });
}
} // namespace atri
