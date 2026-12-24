#include "application/store.hpp"
#include "application/sync_selection.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

namespace atri
{
namespace
{
using Json = Sync::Json;

struct ModuleState
{
    std::string state, error;
    std::int64_t lastSync = 0, upload = 0;
    std::optional<std::int64_t> download;
    bool automatic = false;

    Json Details() const
    {
        Json info;
        info["state"] = state;
        info["last_sync"] = lastSync ? Json(lastSync) : Json(nullptr);
        info["error"] = error;
        info["error_message"] = sync::SyncHint(error);
        info["upload"] = upload;
        info["download"] = download ? Json(*download) : Json(nullptr);
        info["automatic"] = automatic;
        return info;
    }
};

ModuleState ReadModule(Statement& query, const Json& policy, const std::string& module)
{
    query.Bind(3, module);
    ModuleState info;
    bool fork = false;
    if (query.Step())
    {
        info.lastSync = query.Number(0);
        info.error = query.Text(1);
        info.upload = policy.at("direction") != "download" ? query.Number(2) : 0;
        // 尚未检查待下载和已确认没有新数据需要分开显示。
        if (!query.Text(3).empty())
        {
            info.download = query.Number(3);
        }
        info.automatic = query.Number(5) != 0;
        fork = query.Number(4) != 0;
    }
    query.Reset();
    const bool enabled = policy.at("direction") != "disabled" && sync::Includes(policy.at("scope"), module);
    info.state = !enabled ? "disabled"
                 : info.error.starts_with("IDENTITY_") || info.error == "BINDING_CONFLICT"
                     ? "identity_conflict"
                 : !info.error.empty()           ? "failed"
                 : fork                          ? "fork"
                 : info.upload                   ? "pending_upload"
                 : info.download.value_or(0) > 0 ? "pending_download"
                 : info.lastSync                 ? "synced"
                                                 : "unlinked";
    return info;
}

// 摘要与明细在同一处应用作品策略。列表无需构造每个版本的 JSON 和诊断文案。
template <class Visit>
void VisitStatus(Database& db, const std::string& remote, const std::vector<std::string>& games, Visit visit)
{
    std::string sql = R"sql(
        SELECT r.name,r.id,r.options,g.id,g.title,e.id,e.name,b.remote_game,b.remote_edition
        FROM remotes r CROSS JOIN games g JOIN editions e ON e.game_id=g.id
        LEFT JOIN sync_bindings b ON b.edition_id=e.id AND b.remote_id=r.id
        WHERE (?1='' OR r.name=?1) AND g.deleted_at IS NULL AND g.hidden=0
    )sql";
    if (!games.empty())
    {
        sql += " AND g.id IN (SELECT value FROM json_each(?2))";
    }
    sql += " ORDER BY r.name,g.title,e.name";
    auto rows = db.Prepare(sql.c_str());
    rows.Bind(1, remote);
    if (!games.empty())
    {
        rows.Bind(2, Json(games).dump());
    }
    auto query = db.Prepare("SELECT synced_at,error,(SELECT count(*) FROM json_each(dirty)),"
                            "incoming,fork,automatic FROM transfers "
                            "WHERE remote_id=? AND edition_id=? AND module=?");
    std::string current;
    Json options;
    while (rows.Step())
    {
        const auto id = rows.Text(1);
        if (id != current)
        {
            current = id;
            options = Json::parse(rows.Text(2));
            query.Bind(1, id);
        }
        const auto policy = sync::RoutePolicy(db, id, rows.Text(3), options);
        query.Bind(2, rows.Text(5));
        const auto sessions = ReadModule(query, policy, "sessions");
        const auto saves = ReadModule(query, policy, "saves");
        visit(rows, sessions, saves);
    }
}

void Prioritize(std::string& current, const std::string& state)
{
    static constexpr std::string_view priority[] = {"",         "disabled",         "synced",
                                                    "unlinked", "pending_download", "pending_upload",
                                                    "fork",     "failed",           "identity_conflict"};
    if (std::ranges::find(priority, state) > std::ranges::find(priority, current))
    {
        current = state;
    }
}
} // namespace

Result<Sync::Json> Sync::Status(const std::string& remote) const
{
    return Status(remote, "");
}

Result<Sync::Json> Sync::Status(const std::string& remote, const std::string& game) const
{
    if (!std::filesystem::exists(file_))
    {
        return Json::array();
    }
    return storage::Invoke(
        file_, Access::Read,
        [&](Database& db)
        {
            auto result = Json::array();
            std::vector<std::string> games;
            if (!game.empty())
            {
                games.push_back(game);
            }
            VisitStatus(db, remote, games,
                        [&](const Statement& rows, const ModuleState& sessions, const ModuleState& saves)
                        {
                            auto& item = result.emplace_back();
                            item["remote"] = rows.Text(0);
                            item["game_id"] = rows.Text(3);
                            item["title"] = rows.Text(4);
                            item["edition_id"] = rows.Text(5);
                            item["edition"] = rows.Text(6);
                            item["remote_game"] = rows.Text(7);
                            item["remote_edition"] = rows.Text(8);
                            item["sessions"] = sessions.Details();
                            item["saves"] = saves.Details();
                        });
            return result;
        });
}

Result<SyncSummaries> Sync::Summaries(const std::vector<std::string>& games) const
{
    if (games.empty() || !std::filesystem::exists(file_))
    {
        return SyncSummaries();
    }
    return storage::Invoke(
        file_, Access::Read,
        [&](Database& db)
        {
            SyncSummaries result;
            VisitStatus(db, "", games,
                        [&](const Statement& rows, const ModuleState& sessions, const ModuleState& saves)
                        {
                            auto& summary = result[rows.Text(3)];
                            Prioritize(summary.sessions, sessions.state);
                            Prioritize(summary.saves, saves.state);
                        });
            return result;
        });
}
} // namespace atri
