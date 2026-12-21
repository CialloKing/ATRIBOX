#include "provider.hpp"

namespace atri::sources
{
namespace
{
Json BangumiRequest(const std::string& url, const Json& body = nullptr)
{
    // 代理隧道建立后偶尔收不到首字节。仅这两个只读接口允许超时后重连一次，
    // 不为通用 POST、限流或授权失败自动重发请求。
    try
    {
        return Request(url, body);
    }
    catch (const Error& error)
    {
        if (error.code != "SOURCE_TIMEOUT")
        {
            throw;
        }
    }
    return Request(url, body);
}

Subject Bangumi(const Json& data)
{
    Subject result;
    result.external_id = Text(data, "id");
    auto& f = result.fields;
    if (Text(data, "type") != "4")
    {
        return result;
    }
    f["original"] = Text(data, "name");
    f["name_cn"] = Text(data, "name_cn");
    f["description"] = Text(data, "summary");
    f["released"] = Text(data, "date");
    f["cover"] = Text(Field(data, "images"), "large");
    if (f["cover"].empty())
    {
        f["cover"] = Text(data, "image");
    }
    f["tags"] = Lines(Field(data, "tags"));
    f["rating"] = Text(Field(data, "rating"), "score");
    for (const auto& pair : Field(data, "infobox"))
    {
        const auto key = Text(pair, "key");
        if (key == "开发" || key == "开发商" || key == "别名")
        {
            f[key == "别名" ? "aliases" : "developer"] = Lines(Field(pair, "value"), "v");
        }
    }
    return result;
}
} // namespace

Subjects LookupBangumi(const std::string& query, bool exact)
{
    Subjects matches;
    if (exact)
    {
        matches.push_back(Bangumi(BangumiRequest("https://api.bgm.tv/v0/subjects/" + query)));
        return matches;
    }
    Json body;
    body["keyword"] = query;
    body["filter"]["type"].push_back(4);
    const auto result = BangumiRequest("https://api.bgm.tv/v0/search/subjects?limit=8", body);
    for (const auto& item : result.at("data"))
    {
        matches.push_back(Bangumi(item));
    }
    return matches;
}
} // namespace atri::sources
