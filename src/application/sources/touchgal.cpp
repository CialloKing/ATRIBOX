#include "application/accounts.hpp"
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

Subjects LookupTouchGal(const std::string& query, bool exact, MetadataLanguage)
{
    std::vector<std::string> headers;
    headers.push_back(accounts::Authorization(accounts::Service::TouchGal));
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

namespace atri::accounts
{
Result<bool> CheckTouchGal()
{
    try
    {
        std::vector<std::string> headers;
        headers.push_back(Authorization(Service::TouchGal));
        // 自检不需要作品名，只返回验证结论，不传出令牌前缀或应用信息。
        const auto reply = sources::Request("https://developer.touchgal.com/api/v1/me", nullptr, headers);
        const auto& id = reply.at("data").at("applicationId");
        if (reply.at("success") == true && id.is_string() && !id.get_ref<const std::string&>().empty())
        {
            return true;
        }
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const sources::Json::exception&)
    {
    }
    return Error(11, "INVALID_RESPONSE", "无法核对 TouchGal 返回的授权信息");
}
} // namespace atri::accounts
