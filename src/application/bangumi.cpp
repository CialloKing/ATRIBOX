#include "application/bangumi_internal.hpp"
#include "application/sources/provider.hpp"
#include "application/store.hpp"
#include "platform/credential.hpp"

#include <algorithm>

namespace atri::bangumi
{

Link Current(Database& db)
{
    auto row = db.Prepare("SELECT user_id,generation,write_fields FROM bangumi_account");
    if (!row.Step())
    {
        return Link();
    }
    try
    {
        return Link(row.Number(0), row.Text(1), Json::parse(row.Text(2)).get<std::set<std::string>>());
    }
    catch (const Json::exception&)
    {
        throw Error(11, "INVALID_ACCOUNT", "Bangumi 授权设置损坏，请解除后重新关联");
    }
}

void CheckLink(Database& db, const Link& link)
{
    if (Current(db) != link)
    {
        throw Error(7, "ACCOUNT_CHANGED", "Bangumi 关联或授权已变更，请重新核对");
    }
}

static Json Describe(const Link& link, bool verified)
{
    Json result;
    result["linked"] = link.id != 0;
    result["verified"] = verified;
    result["write_fields"] = link.fields;
    if (link.id)
    {
        result["user_id"] = link.id;
    }
    return result;
}

[[noreturn]] static void Invalid()
{
    throw Error(11, "INVALID_RESPONSE", "无法核对 Bangumi 返回的账号或收藏");
}

Session Verify(const Link& link)
{
    const auto token = ReadCredential("AtriBox/metadata/bangumi", "ATRIBOX_BANGUMI_TOKEN");
    if (token.empty())
    {
        throw Error(5, "SOURCE_TOKEN_REQUIRED",
                    "请为 Bangumi 配置通用凭据 AtriBox/metadata/bangumi 或进程环境 ATRIBOX_BANGUMI_TOKEN");
    }
    if (token.size() > 4096 ||
        token.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~+/=") !=
            token.npos)
    {
        throw Error(5, "INVALID_CREDENTIAL", "请检查 Bangumi 访问令牌格式");
    }
    Session session;
    session.headers.push_back("Authorization: Bearer " + token);
    try
    {
        const auto me = sources::Request("https://api.bgm.tv/v0/me", nullptr, session.headers);
        if (!me.at("id").is_number_integer() || me.at("id") <= 0)
        {
            Invalid();
        }
        session.id = me.at("id").get<std::int64_t>();
        session.username = me.at("username").get<std::string>();
        if (session.id < 1 || session.username.empty() || session.username == "." ||
            session.username == ".." || session.username == "-")
        {
            Invalid();
        }
        // 令牌可在程序之外替换，不能把另一账号的收藏合入原账号的同步记录。
        if (link.id && session.id != link.id)
        {
            throw Error(5, "ACCOUNT_MISMATCH", "当前令牌属于另一 Bangumi 账号，请核对或先解除关联");
        }
        return session;
    }
    catch (const Json::exception&)
    {
        Invalid();
    }
}

void CheckStop(std::stop_token stop)
{
    if (stop.stop_requested())
    {
        throw Error(6, "CANCELLED", "已取消收藏操作");
    }
}

static std::string UserUrl(const Session& session)
{
    return "https://api.bgm.tv/v0/users/" + EncodeQuery(session.username) + "/collections";
}

static constexpr std::string_view statuses[] = {"unplayed", "wishlist", "completed",
                                                "playing",  "paused",   "dropped"};

static Json Entry(const Json& item)
{
    const auto& type = item.at("type");
    const auto& rating = item.at("rate");
    if (item.at("subject_type") != 4 || !item.at("subject_id").is_number_integer() ||
        !type.is_number_integer() || type < 1 || type > 5 || !rating.is_number_integer() || rating < 0 ||
        rating > 10 || !item.at("tags").is_array() || !item.at("private").is_boolean())
    {
        Invalid();
    }
    const auto id = item.at("subject_id").dump();
    if (!ValidExternalId("bangumi", id))
    {
        Invalid();
    }
    auto comment = item.value("comment", "");
    if (comment.size() > 1024 * 1024 || comment.find('\0') != comment.npos)
    {
        Invalid();
    }
    std::set<std::string> tags;
    for (const auto& tag : item.at("tags"))
    {
        const auto& value = tag.get_ref<const std::string&>();
        if (value.empty() || value.find('\0') != value.npos || value.find_first_of("\r\n") != value.npos ||
            storage::RequireTag(value) != value)
        {
            Invalid();
        }
        tags.insert(value);
    }
    Json result;
    result["subject_id"] = id;
    result["private"] = item.at("private");
    const auto& subject = sources::Field(item, "subject");
    auto title = sources::Text(subject, "name_cn");
    result["title"] = title.empty() ? sources::Text(subject, "name") : title;
    auto& values = result["values"];
    values["status"] = std::string(statuses[type.get<int>()]);
    values["rating"] = rating;
    values["comment"] = std::move(comment);
    values["tags"] = std::move(tags);
    return result;
}

Json FetchEntry(const Session& session, const std::string& subject)
{
    try
    {
        auto item = Entry(sources::Request(UserUrl(session) + "/" + subject, nullptr, session.headers));
        if (item.at("subject_id") != subject || item.at("private").get<bool>())
        {
            throw Error(7, "PLAN_CHANGED", "收藏条目或可见性已变更，请重新预览");
        }
        return item.at("values");
    }
    catch (const Json::exception&)
    {
        Invalid();
    }
}

void Patch(const Session& session, const std::string& subject, const Json& values)
{
    Json body = Json::object();
    for (const auto& [field, value] : values.items())
    {
        if (field == "status")
        {
            const auto it = std::ranges::find(statuses, value.get<std::string>());
            if (it == std::end(statuses) || it == std::begin(statuses))
            {
                throw Error(2, "INVALID_FIELD", "未游玩不能转换成站点收藏状态");
            }
            body["type"] = it - std::begin(statuses);
        }
        else if (field == "rating" || field == "tags" || field == "comment")
        {
            body[field == "rating" ? "rate" : field] = value;
        }
        else
        {
            throw Error(2, "INVALID_FIELD", "不支持此收藏字段");
        }
    }
    auto result = PublicRequest("https://api.bgm.tv/v0/users/-/collections/" + subject, body.dump(),
                                session.headers, JsonMethod::Patch);
    if (auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
}

Entries Fetch(Database& db, const Link& link, const Session& session, std::stop_token stop)
{
    Entries result;
    std::int64_t total = -1;
    std::size_t bytes = 0;
    try
    {
        do
        {
            CheckStop(stop);
            CheckLink(db, link);
            auto text = sources::RequestText(
                UserUrl(session) + "?subject_type=4&limit=50&offset=" + std::to_string(result.size()), "",
                session.headers);
            CheckStop(stop);
            bytes += text.size();
            if (bytes > 64 * 1024 * 1024)
            {
                throw Error(11, "RESPONSE_TOO_LARGE", "收藏超过单次预览限制");
            }
            const auto page = Json::parse(text);
            const auto& items = page.at("data");
            const auto& count = page.at("total");
            // 分页期间收藏若移动或重复，不能用残缺清单生成确认计划。
            if (!count.is_number_integer() || count < 0 || count > 100000 || (total >= 0 && count != total) ||
                page.at("offset") != result.size() || !items.is_array() || items.size() > 50 ||
                result.size() + items.size() > count || (items.empty() && count > 0))
            {
                Invalid();
            }
            total = count.get<std::int64_t>();
            for (const auto& item : items)
            {
                auto record = Entry(item);
                auto id = record.at("subject_id").get<std::string>();
                if (!result.emplace(std::move(id), std::move(record)).second)
                {
                    Invalid();
                }
            }
        } while (result.size() < static_cast<std::size_t>(total));
    }
    catch (const Json::exception&)
    {
        Invalid();
    }
    return result;
}

Result<Json> Authorize(const std::filesystem::path& file, std::int64_t user,
                       const std::vector<std::string>& fields, bool confirmed)
{
    if (!confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请确认允许写回的收藏字段");
    }
    std::set<std::string> allowed;
    for (const auto& field : fields)
    {
        if ((field != "status" && field != "rating" && field != "tags" && field != "comment") ||
            !allowed.insert(field).second)
        {
            return Error(2, "INVALID_FIELD", "请选择不重复的收藏字段");
        }
    }
    return storage::Invoke(file, Access::Write,
                           [&](Database& db)
                           {
                               Transaction tx(db);
                               auto link = Current(db);
                               if (!link.id || link.id != user)
                               {
                                   throw Error(5, "ACCOUNT_MISMATCH", "请先核对已关联的 Bangumi 账号编号");
                               }
                               if (link.fields != allowed)
                               {
                                   // 即使重新授予相同范围，撤权前生成的计划也不能恢复使用。
                                   auto save =
                                       db.Prepare("UPDATE bangumi_account SET generation=?,write_fields=?");
                                   save.Bind(1, NewId());
                                   save.Bind(2, Json(allowed).dump());
                                   save.Step();
                                   link.fields = std::move(allowed);
                               }
                               tx.Commit();
                               return Describe(link, false);
                           });
}

Result<Json> Account(const std::filesystem::path& file, const std::string& action, bool confirmed,
                     std::stop_token stop)
{
    const bool read = action == "status" || action == "check";
    if (!read && action != "link" && action != "unlink")
    {
        return Error(2, "INVALID_ARGUMENT", "未知 Bangumi 账号操作");
    }
    if (!read && !confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请明确确认 Bangumi 账号变更");
    }
    std::error_code ec;
    if (action == "status" && !std::filesystem::exists(file, ec) && !ec)
    {
        return Describe(Link(), false);
    }
    return storage::Invoke(
        file,
        read               ? Access::Read
        : action == "link" ? Access::Create
                           : Access::Write,
        [&](Database& db)
        {
            if (action == "unlink")
            {
                // 即使令牌已失效或断网，也必须能清除本机授权。
                db.Execute("DELETE FROM bangumi_account");
                return Describe(Link(), false);
            }
            auto link = Current(db);
            if (action == "status")
            {
                return Describe(link, false);
            }
            if (action == "check" && !link.id)
            {
                throw Error(5, "ACCOUNT_REQUIRED", "请先关联 Bangumi 账号");
            }
            CheckStop(stop);
            const auto session = Verify(link);
            CheckStop(stop);
            Transaction tx(db, read ? Access::Read : Access::Write);
            CheckLink(db, link);
            if (!link.id)
            {
                link.id = session.id;
                link.generation = NewId();
                auto save =
                    db.Prepare("INSERT INTO bangumi_account(singleton,user_id,generation) VALUES(1,?,?)");
                save.Bind(1, link.id);
                save.Bind(2, link.generation);
                save.Step();
            }
            tx.Commit();
            return Describe(link, true);
        });
}
} // namespace atri::bangumi
