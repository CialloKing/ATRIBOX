#include "application/bangumi_internal.hpp"
#include "application/library_fields.hpp"
#include "application/store.hpp"
#include "core/content.hpp"

namespace atri::bangumi
{
namespace
{
using Choices = std::map<std::string, Fields>;

Link RequireLink(Database& db)
{
    auto link = Current(db);
    if (!link.id)
    {
        throw Error(5, "ACCOUNT_REQUIRED", "请先关联 Bangumi 账号");
    }
    return link;
}

bool CanUpload(const std::string& field, const Json& value)
{
    if (field == "status")
    {
        return value != "unplayed";
    }
    try
    {
        // 与个人游戏库传输共用本机路径保护，笔记本身从不参加收藏同步。
        if (field == "comment")
        {
            sync::ValidateField("note", value);
        }
        if (field == "tags")
        {
            for (const auto& item : value)
            {
                const auto tag = item.get<std::string>();
                if (tag.find_first_of(" \t\r\n") != tag.npos)
                {
                    return false;
                }
                sync::ValidateField("tag." + tag, true);
            }
        }
    }
    catch (const Error&)
    {
        return false;
    }
    return true;
}

const char* Direction(const std::string& field, const Json& local, const Json& remote, bool enabled,
                      const Fields& baseline)
{
    if (local == remote)
    {
        return "equal";
    }
    if (!enabled)
    {
        return "download";
    }
    if (auto it = baseline.find(field); it != baseline.end())
    {
        if (it->second == Digest(local.dump()))
        {
            return "download";
        }
        return it->second == Digest(remote.dump()) ? "upload" : "conflict";
    }
    // 缺少共同基线时，双方各有内容就必须交给玩家选择。
    const auto missing = [&](const Json& value)
    {
        return (field == "status" && value == "unplayed") || value == 0 || value == "" || value.empty();
    };
    return missing(local) ? "download" : missing(remote) ? "upload" : "conflict";
}

Json Compare(Database& db, const Link& link, const Entries& entries)
{
    CheckLink(db, link);
    Json result;
    result["user_id"] = link.id;
    result["write_fields"] = link.fields;
    auto& matched = result["matched"] = Json::array();
    auto& unmatched = result["unmatched"] = Json::array();
    // 已绑定的隐藏作品也要参与排除，不能借未匹配清单暴露其标题或条目号。
    auto row =
        db.Prepare("SELECT g.id,g.title,g.revision,g.status,g.hidden,g.deleted_at IS NOT NULL,"
                   "r.rating,r.comment FROM external_ids x JOIN games g ON g.id=x.game_id "
                   "LEFT JOIN reviews r ON r.game_id=g.id WHERE x.source='bangumi' AND x.external_id=?");
    auto tags = db.Prepare("SELECT tag FROM personal_tags WHERE game_id=? ORDER BY tag");
    auto saved = db.Prepare("SELECT field,digest FROM bangumi_baselines WHERE game_id=? AND subject_id=?");
    for (const auto& [id, remote] : entries)
    {
        if (remote.at("private").get<bool>())
        {
            continue;
        }
        row.Reset();
        row.Bind(1, id);
        if (!row.Step())
        {
            unmatched.push_back(remote);
            continue;
        }
        if (row.Number(4) || row.Number(5))
        {
            continue;
        }
        const auto game = row.Text(0);
        Json item;
        item["game_id"] = game;
        item["title"] = row.Text(1);
        item["revision"] = row.Number(2);
        item["subject_id"] = id;
        item["subject_title"] = remote.at("title");
        Json local;
        local["status"] = row.Text(3);
        local["rating"] = row.Number(6);
        local["comment"] = row.Text(7);
        auto& values = local["tags"] = Json::array();
        tags.Reset();
        tags.Bind(1, game);
        while (tags.Step())
        {
            values.push_back(tags.Text(0));
        }
        Fields baseline;
        saved.Reset();
        saved.Bind(1, game);
        saved.Bind(2, id);
        while (saved.Step())
        {
            baseline.emplace(saved.Text(0), saved.Text(1));
        }
        for (const auto& [field, value] : remote.at("values").items())
        {
            auto& diff = item["fields"][field];
            diff["local"] = local.at(field);
            diff["remote"] = value;
            const bool enabled = link.fields.contains(field);
            diff["direction"] = Direction(field, local.at(field), value, enabled, baseline);
            diff["can_upload"] = enabled && local.at(field) != value && CanUpload(field, local.at(field));
        }
        matched.push_back(std::move(item));
    }
    result["plan"] = Digest(link.generation + result.dump());
    return result;
}

void SaveBaseline(Database& db, const std::string& game, const std::string& subject, const std::string& field,
                  const Json& value)
{
    auto save = db.Prepare("INSERT INTO bangumi_baselines(game_id,subject_id,field,digest) VALUES(?,?,?,?) "
                           "ON CONFLICT(game_id,subject_id,field) DO UPDATE SET digest=excluded.digest");
    save.Bind(1, game);
    save.Bind(2, subject);
    save.Bind(3, field);
    save.Bind(4, Digest(value.dump()));
    save.Step();
}

void CommitFields(Database& db, const Json& item, const Fields& selected)
{
    const auto game = item.at("game_id").get<std::string>();
    const auto subject = item.at("subject_id").get<std::string>();
    sync::Records changes;
    for (const auto& [field, diff] : item.at("fields").items())
    {
        const auto& remote = diff.at("remote");
        if (diff.at("direction") == "equal")
        {
            // 只有确认过的作品建立基线，预览不留下任何同步状态。
            SaveBaseline(db, game, subject, field, remote);
            continue;
        }
        if (!selected.contains(field))
        {
            continue;
        }
        if (selected.at(field) == "upload")
        {
            SaveBaseline(db, game, subject, field, diff.at("local"));
            continue;
        }
        if (field == "tags")
        {
            for (const auto& tag : diff.at("local"))
            {
                changes["tag." + tag.get<std::string>()] = false;
            }
            for (const auto& tag : remote)
            {
                changes["tag." + tag.get<std::string>()] = true;
            }
        }
        else
        {
            changes[field] = remote;
        }
        SaveBaseline(db, game, subject, field, remote);
    }
    sync::ApplyFields(db, game, false, changes);
}

Choices Resolve(const Json& plan, const Request& request)
{
    if (plan.at("plan") != request.plan)
    {
        throw Error(7, "PLAN_CHANGED", "账号、作品或收藏已变化，请重新预览");
    }
    std::map<std::string, const Json*> index;
    for (const auto& item : plan.at("matched"))
    {
        index.emplace(item.at("game_id").get<std::string>(), &item.at("fields"));
    }
    Choices choices;
    for (const auto& choice : request.selected)
    {
        const auto it = index.find(choice.game);
        if (it == index.end() || !it->second->contains(choice.field) ||
            (choice.direction != "download" && choice.direction != "upload") ||
            !choices[choice.game].emplace(choice.field, choice.direction).second)
        {
            throw Error(2, "INVALID_SELECTION", "请选择已匹配作品和不重复的收藏字段");
        }
        if (choice.direction == "upload" && !it->second->at(choice.field).at("can_upload").get<bool>())
        {
            throw Error(5, "PERMISSION_DENIED", "字段未获授权、没有差异或无法安全写回，请重新核对");
        }
    }
    return choices;
}
void CheckItem(Database& db, const Link& link, const Json& item, const Json& remote)
{
    Entries single;
    single.emplace(item.at("subject_id").get<std::string>(), remote);
    const auto current = Compare(db, link, single);
    const auto& rows = current.at("matched");
    if (rows.size() != 1 || rows.front() != item)
    {
        throw Error(7, "PLAN_CHANGED", "作品、关联或可见性已变化，请重新预览");
    }
}

void Exchange(Database& db, const Session& session, const Link& link, const Json& item, const Json& remote,
              const Fields& selected, std::stop_token stop)
{
    const auto subject = item.at("subject_id").get<std::string>();
    auto upload = Json::object();
    auto expected = remote.at("values");
    for (const auto& [field, direction] : selected)
    {
        if (direction == "upload")
        {
            upload[field] = item.at("fields").at(field).at("local");
            expected[field] = upload.at(field);
        }
    }
    CheckStop(stop);
    if (!upload.empty())
    {
        CheckLink(db, link);
        if (FetchEntry(session, subject) != remote.at("values"))
        {
            throw Error(7, "PLAN_CHANGED", "站点收藏已变化，请重新预览");
        }
        {
            Transaction read(db, Access::Read);
            CheckItem(db, link, item, remote);
        }
        CheckStop(stop);
        Patch(session, subject, upload);
        // 远端写入不能与本机事务原子提交。即使请求已返回成功也必须回读，再记录共同基线。
        CheckLink(db, link);
        if (FetchEntry(session, subject) != expected)
        {
            throw Error(7, "WRITE_UNVERIFIED", "站点回读与预期不一致，请重新预览后核对");
        }
    }
    Transaction write(db);
    CheckItem(db, link, item, remote);
    CommitFields(db, item, selected);
    write.Commit();
}

Json Process(Database& db, const Session& session, const Link& link, const Entries& entries,
             const Request& request, bool exchange)
{
    // 纯导入作为一次本机事务提交。含站点写入时逐作品核对，等待网络时释放数据库锁。
    std::optional<Transaction> tx;
    tx.emplace(db, exchange ? Access::Read : Access::Write);
    const auto plan = Compare(db, link, entries);
    const auto choices = Resolve(plan, request);
    if (exchange)
    {
        tx.reset();
    }
    Json result;
    auto& items = result["items"] = Json::array();
    int failed = 0;
    for (const auto& item : plan.at("matched"))
    {
        const auto game = item.at("game_id").get<std::string>();
        const auto it = choices.find(game);
        if (it == choices.end())
        {
            continue;
        }
        Json applied;
        applied["game_id"] = game;
        applied["fields"] = it->second;
        if (exchange)
        {
            try
            {
                Exchange(db, session, link, item, entries.at(item.at("subject_id").get<std::string>()),
                         it->second, request.stop);
                applied["ok"] = true;
            }
            catch (const Error& error)
            {
                ++failed;
                applied["ok"] = false;
                auto& detail = applied["error"];
                detail["exit_code"] = error.exit_code;
                detail["code"] = error.code;
                detail["message"] = error.message;
                detail["retryable"] = error.retryable;
            }
        }
        else
        {
            CheckStop(request.stop);
            CommitFields(db, item, it->second);
            applied["ok"] = true;
        }
        items.push_back(std::move(applied));
    }
    result["failed"] = failed;
    if (tx)
    {
        CheckStop(request.stop);
        tx->Commit();
    }
    return result;
}

} // namespace

Result<Json> Preview(const std::filesystem::path& file, std::stop_token stop)
{
    return storage::Invoke(file, Access::Read,
                           [&](Database& db)
                           {
                               CheckStop(stop);
                               const auto link = RequireLink(db);
                               const auto entries = Fetch(db, link, Verify(link), stop);
                               Transaction tx(db, Access::Read);
                               auto result = Compare(db, link, entries);
                               CheckStop(stop);
                               return result;
                           });
}

Result<Json> Apply(const std::filesystem::path& file, const Request& request)
{
    if (!request.confirmed || request.plan.empty() || request.selected.empty())
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先预览，选择作品和字段并确认");
    }
    return storage::Invoke(file, Access::Write,
                           [&](Database& db)
                           {
                               CheckStop(request.stop);
                               const auto link = RequireLink(db);
                               bool exchange = false;
                               for (const auto& choice : request.selected)
                               {
                                   if (choice.direction == "upload")
                                   {
                                       exchange = true;
                                       if (!link.fields.contains(choice.field))
                                       {
                                           throw Error(5, "PERMISSION_DENIED", "未授权该字段写回 Bangumi");
                                       }
                                   }
                               }
                               const auto session = Verify(link);
                               const auto entries = Fetch(db, link, session, request.stop);
                               return Process(db, session, link, entries, request, exchange);
                           });
}
} // namespace atri::bangumi
