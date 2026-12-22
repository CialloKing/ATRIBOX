#include "application/automation.hpp"
#include "application/save_internal.hpp"
#include "application/sync_internal.hpp"

#include <algorithm>
#include <array>
#include <sodium.h>

namespace atri::automation
{
namespace
{
namespace fs = std::filesystem;

Json Grant(Database& db, const Json& catalog, const Json& args)
{
    Json scope;
    scope["operations"] = args.at("operation");
    scope["game"] = args.value("game", "");
    scope["root"] = "";
    scope["remote"] = "";
    scope["preapprove"] = args.value("preapprove", false);
    const auto ttl = args.value("ttl", std::int64_t(3600));
    if (ttl < 1 || ttl > 30 * 86400 || scope.at("operations").empty())
    {
        throw Error(2, "INVALID_GRANT", "请指定操作和 1 至 2592000 秒的授权时长");
    }
    if (args.contains("game"))
    {
        scope["game"] = storage::Find(db, args.at("game")).id;
    }
    if (args.contains("root"))
    {
        const auto root = FromUtf8(args.at("root"));
        CheckPath(root);
        if (!fs::is_directory(root))
        {
            throw Error(2, "INVALID_GRANT", "授权根必须是已存在的绝对目录");
        }
        scope["root"] = Utf8(fs::canonical(root));
    }
    if (args.contains("remote"))
    {
        const auto target = sync::Target(db, args.at("remote"));
        scope["remote"] = target.at("name");
        scope["remote_id"] = target.at("id");
    }
    for (const auto& item : scope.at("operations"))
    {
        const auto op = item.get<std::string>();
        if (!catalog.contains(op) || catalog.at(op).at("permission") == "owner")
        {
            throw Error(5, "PERMISSION_DENIED", "操作未开放给助手");
        }
        if ((op.starts_with("sync.") && !args.contains("remote")) ||
            ((op == "library.scan" || op == "rule.import" || op == "rule.observe" || op == "game.relocate" ||
              op == "game.install") &&
             !args.contains("root")) ||
            (catalog.at(op).at("permission") == "approval" && !args.contains("game")) ||
            (op == "game.add" && args.contains("game")) ||
            (scope.at("preapprove") && (op == "game.remove" || op == "game.unlink")))
        {
            throw Error(2, "INVALID_GRANT", "操作与作品、目录、同步目标或预授权范围不匹配");
        }
    }

    if (sodium_init() < 0)
    {
        throw Error(1, "RANDOM_UNAVAILABLE", "无法生成授权凭据");
    }
    std::array<char, 32> random;
    randombytes_buf(random.data(), random.size());
    const auto token = Digest(std::string_view(random.data(), random.size()));
    const auto id = NewId();
    auto insert = db.Prepare("INSERT INTO grants(id,token_hash,scope,expires) "
                             "VALUES(?,?,?,unixepoch()+?) RETURNING expires");
    insert.Bind(1, id);
    insert.Bind(2, Digest(token));
    insert.Bind(3, scope.dump());
    insert.Bind(4, ttl);
    insert.Step();
    Json result;
    result["id"] = id;
    result["token"] = token;
    result["scope"] = scope;
    result["expires"] = insert.Number(0);
    return result;
}
} // namespace

bool Identity::Owner() const
{
    return actor == "owner" && source == "cli";
}

bool Identity::Allows(const Json& spec) const
{
    if (Owner())
    {
        return true;
    }
    const auto& ops = scope.at("operations");
    return spec.at("permission") != "owner" && std::ranges::find(ops, spec.at("operation")) != ops.end();
}

Identity Identify(const Library& library, const std::string& source, const std::string& token)
{
    if (token.empty())
    {
        if (source == "cli")
        {
            return Identity("owner", source, Json::object());
        }
        Json reader;
        // clang-format off
        reader["operations"] =
        {
            "game.list", "game.search", "game.show", "metadata.show",
            "session.list", "save.list", "doctor.run"
        };
        // clang-format on
        return Identity("reader", source, reader);
    }
    storage::CheckLocalDatabase(library.File());
    if (fs::exists(library.File()))
    {
        auto db = storage::OpenLibrary(library.File(), Access::Read);
        auto grant = db.Prepare("SELECT id,scope FROM grants WHERE token_hash=? "
                                "AND revoked=0 AND expires>unixepoch()");
        grant.Bind(1, Digest(token));
        if (grant.Step())
        {
            return Identity(grant.Text(0), source, Json::parse(grant.Text(1)));
        }
    }
    throw Error(5, "PERMISSION_DENIED", "凭据无效、已撤销或已过期");
}

Json Manage(const Library& library, const Identity& user, const Json& catalog, const Request& request)
{
    if (!user.Owner())
    {
        throw Error(5, "PERMISSION_DENIED", "授权管理仅限档案所有者");
    }
    const auto& op = request.operation;
    const auto& args = request.arguments;
    storage::CheckLocalDatabase(library.File());
    const bool listing = op == "agent.grants" || op == "agent.plans";
    if (!listing && !args.value("yes", false))
    {
        throw Error(6, "CONFIRMATION_REQUIRED", "请由档案所有者核对后使用 --yes");
    }
    if (listing && !fs::exists(library.File()))
    {
        return Json::array();
    }
    auto db = storage::OpenLibrary(library.File(), listing               ? Access::Read
                                                   : op == "agent.grant" ? Access::Create
                                                                         : Access::Write);
    if (op == "agent.grant")
    {
        return Grant(db, catalog, args);
    }
    if (listing)
    {
        auto rows = Json::array();
        if (op == "agent.grants")
        {
            auto grants = db.Prepare("SELECT id,scope,expires,revoked FROM grants ORDER BY rowid DESC");
            while (grants.Step())
            {
                Json row;
                row["id"] = grants.Text(0);
                row["scope"] = Json::parse(grants.Text(1));
                if (storage::ContainsPrivateData(db, grants.Text(1)))
                {
                    row["scope"] = nullptr;
                }
                row["expires"] = grants.Number(2);
                row["revoked"] = grants.Number(3) != 0;
                rows.push_back(std::move(row));
            }
        }
        else
        {
            auto plans =
                db.Prepare("SELECT id,actor,operation,preview,expires,state FROM approvals "
                           "WHERE expires>unixepoch() AND state IN ('pending','approved') "
                           "AND actor IN (SELECT id FROM grants WHERE revoked=0 AND expires>unixepoch()) "
                           "ORDER BY rowid DESC");
            while (plans.Step())
            {
                if (storage::ContainsPrivateData(db, plans.Text(3)))
                {
                    continue;
                }
                auto row = Json::parse(plans.Text(3));
                row["plan_id"] = plans.Text(0);
                row["actor"] = plans.Text(1);
                row["operation"] = plans.Text(2);
                row["expires"] = plans.Number(4);
                row["state"] = plans.Text(5);
                rows.push_back(std::move(row));
            }
        }
        return rows;
    }
    const auto id = args.at("id").get<std::string>();
    const bool revoke = op == "agent.revoke";
    auto change = db.Prepare(
        revoke ? "UPDATE grants SET revoked=1 WHERE id=?1 AND revoked=0"
               : "UPDATE approvals SET state=?2 WHERE id=?1 AND state='pending' AND expires>unixepoch() "
                 "AND actor IN (SELECT id FROM grants WHERE revoked=0 AND expires>unixepoch())");
    change.Bind(1, id);
    const std::string state = revoke ? "revoked" : op == "agent.approve" ? "approved" : "denied";
    if (!revoke)
    {
        change.Bind(2, state);
    }
    change.Step();
    if (db.Changes() == 0)
    {
        throw Error(7, "STALE_AUTHORIZATION", "授权或计划不存在、已处理或已过期");
    }
    Json result;
    result["id"] = id;
    result["state"] = state;
    return result;
}
} // namespace atri::automation
