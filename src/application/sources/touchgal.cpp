#include "platform/credential.hpp"
#include "provider.hpp"

#include <algorithm>

namespace atri::sources
{
namespace
{
Subject TouchGal(const Json& game)
{
    Subject result;
    result.external_id = Text(game, "uniqueId");
    auto& f = result.fields;
    f["original"] = Text(game, "name");
    f["aliases"] = Lines(Field(game, "aliases"));
    f["description"] = Text(game, "introduction");
    f["developer"] = Lines(Field(game, "companies"));
    f["released"] = Text(game, "releaseDate");
    f["tags"] = Lines(Field(game, "tags"));
    const auto& rating = Field(game, "rating");
    if (Field(rating, "count") > 0)
    {
        f["rating"] = Text(rating, "average");
    }
    // 接口只保证提供横幅地址，不将它当作可下载的主封面。
    const auto banner = Text(game, "bannerUrl");
    if (banner.starts_with("https://"))
    {
        f["background"] = banner;
    }
    return result;
}
} // namespace

static std::string TouchGalToken()
{
    const auto token = ReadCredential("AtriBox/metadata/touchgal", "ATRIBOX_TOUCHGAL_TOKEN");
    if (token.empty())
    {
#ifdef _WIN32
        throw Error(5, "SOURCE_TOKEN_REQUIRED",
                    "请将 TouchGal API 令牌保存为 Windows 通用凭据 AtriBox/metadata/touchgal 的密码，"
                    "或设置 ATRIBOX_TOUCHGAL_TOKEN");
#else
        throw Error(5, "SOURCE_TOKEN_REQUIRED", "缺少 TouchGal API 令牌，请配置 ATRIBOX_TOUCHGAL_TOKEN");
#endif
    }
    if (!token.starts_with("tgal_live_") || token.size() > 4096 ||
        token.find_first_of(" \r\n\t") != token.npos || token.find('\0') != token.npos)
    {
        throw Error(5, "INVALID_CREDENTIAL", "请检查 TouchGal API 令牌的格式");
    }
    return token;
}

bool HasTouchGalToken()
{
    try
    {
        return !TouchGalToken().empty();
    }
    catch (const Error&)
    {
        return false;
    }
}

Subjects LookupTouchGal(const std::string& query, bool exact, MetadataLanguage)
{
    const auto token = TouchGalToken();
    if (!exact)
    {
        // 接口限制按 Unicode 字符数计算，UTF-8 的续字节不另计。
        const auto length = std::ranges::count_if(query,
                                                  [](unsigned char c)
                                                  {
                                                      return (c & 0xc0) != 0x80;
                                                  });
        if (length < 3 || length > 100)
        {
            throw Error(2, "INVALID_QUERY", "TouchGal 检索词需要 3 至 100 个字符");
        }
    }
    std::vector<std::string> headers;
    headers.push_back("Authorization: Bearer " + token);
    const auto path = exact ? query : "search?keyword=" + EncodeQuery(query) + "&page=1&limit=8";
    const auto reply = Request("https://developer.touchgal.com/api/v1/games/" + path, nullptr, headers);
    if (reply.at("success") != true || !reply.at("data").is_object())
    {
        throw Error(11, "INVALID_RESPONSE", "TouchGal 未返回有效的作品资料");
    }
    const auto& data = reply.at("data");
    Subjects matches;
    if (exact)
    {
        matches.push_back(TouchGal(data));
    }
    else
    {
        for (const auto& item : data.at("items").get_ref<const Json::array_t&>())
        {
            matches.push_back(TouchGal(item));
        }
    }
    return matches;
}
} // namespace atri::sources
