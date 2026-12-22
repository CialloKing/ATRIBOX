#include "provider.hpp"

#include <mutex>

namespace atri::sources
{
namespace
{
Json Archive(const std::string& path)
{
    // 月幕要求串行访问。只在进程内复用公共令牌，过期后最多重取一次。
    static std::mutex mutex;
    static std::string token;
    const std::lock_guard guard(mutex);
    for (int attempt = 0;; ++attempt)
    {
        if (token.empty())
        {
            // https://www.ymgal.games/developer 公布的共享客户端，仅用于非商业公开查询。
            const auto auth = Request("https://www.ymgal.games/oauth/token?grant_type=client_credentials"
                                      "&client_id=ymgal&client_secret=luna0327&scope=public");
            const auto value = Text(auth, "access_token");
            if (value.empty() || value.size() > 4096 || value.find_first_of("\r\n") != std::string::npos ||
                value.find('\0') != std::string::npos)
            {
                throw Error(11, "INVALID_RESPONSE", "月幕未返回有效的公共访问令牌");
            }
            token = value;
        }
        try
        {
            std::vector<std::string> headers;
            headers.emplace_back("Accept: application/json;charset=utf-8");
            headers.emplace_back("version: 1");
            headers.push_back("Authorization: Bearer " + token);
            auto reply = Request("https://www.ymgal.games/open/archive" + path, nullptr, headers);
            const auto code = reply.at("code").get<int>();
            if (code == 0 && reply.at("success") == true)
            {
                return std::move(reply.at("data"));
            }
            if (code == 401)
            {
                throw Error(8, "SOURCE_UNAUTHORIZED", "月幕公共访问令牌已失效");
            }
            if (code == 404 || code == 614)
            {
                throw Error(3, "SUBJECT_NOT_FOUND", "月幕未找到对应的条目");
            }
            throw Error(8, "SOURCE_UNAVAILABLE", "月幕请求失败，站点状态码 " + std::to_string(code),
                        code == 30 || code == 50 || code == 429);
        }
        catch (const Error& error)
        {
            if (error.code != "SOURCE_UNAUTHORIZED")
            {
                throw;
            }
            token.clear();
            if (attempt != 0)
            {
                throw;
            }
        }
    }
}

Subject YmGal(const Json& game, bool exact)
{
    Subject result;
    result.external_id = Text(game, exact ? "gid" : "id");
    auto& f = result.fields;
    f["original"] = Text(game, "name");
    f["name_cn"] = Text(game, "chineseName");
    f["aliases"] = Lines(Field(game, "extensionName"));
    f["released"] = Text(game, "releaseDate");
    f["cover"] = Text(game, "mainImg");
    f["description"] = Text(game, "introduction");
    f["developer"] = Text(game, "orgName");
    return result;
}
} // namespace

Subjects LookupYmGal(const std::string& query, bool exact, MetadataLanguage)
{
    Subjects matches;
    if (!exact)
    {
        const auto page =
            Archive("/search-game?mode=list&pageNum=1&pageSize=8&keyword=" + EncodeQuery(query));
        for (const auto& hit : page.at("result"))
        {
            matches.push_back(YmGal(hit, false));
        }
        return matches;
    }
    const auto details = Archive("?gid=" + query);
    const auto& game = details.at("game");
    auto result = YmGal(game, true);
    // 角色和声优已经随详情返回，不能对每一项再发一次请求。
    for (const auto& role : Field(game, "characters"))
    {
        const auto& character = Field(Field(details, "cidMapping"), Text(role, "cid").c_str());
        const auto& voice = Field(Field(details, "pidMapping"), Text(role, "cvId").c_str());
        auto name = Text(character, "chineseName");
        AddCharacter(result.fields, name.empty() ? Text(character, "name") : name, Text(voice, "name"));
    }
    matches.push_back(std::move(result));
    return matches;
}
} // namespace atri::sources
