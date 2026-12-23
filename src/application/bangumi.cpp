#include "application/bangumi.hpp"
#include "application/sources/provider.hpp"
#include "application/store.hpp"
#include "platform/credential.hpp"

namespace atri::bangumi
{
namespace
{
struct Link
{
    std::int64_t id = 0;
    std::string generation;
    std::set<std::string> fields;
    bool operator==(const Link&) const = default;
};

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

Json Describe(const Link& link, bool verified)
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

[[noreturn]] void Invalid()
{
    throw Error(11, "INVALID_RESPONSE", "无法核对 Bangumi 返回的账号或收藏");
}

struct Session
{
    std::int64_t id;
    std::string username;
    std::vector<std::string> headers;
};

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
} // namespace

Result<Json> Account(const std::filesystem::path& file, const std::string& action, bool confirmed)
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
            const auto session = Verify(link);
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
