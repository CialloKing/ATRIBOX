#include "provider.hpp"

namespace atri::sources
{
namespace
{
Json BangumiRequest(const std::string& query, bool exact)
{
    const std::string url =
        exact ? "https://api.bgm.tv/v0/subjects/" + query : "https://api.bgm.tv/v0/search/subjects?limit=8";
    Json body;
    if (!exact)
    {
        body["keyword"] = query;
        body["filter"]["type"].push_back(4);
    }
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
    if (exact)
    {
        return Request(url);
    }

    // 同一个 POST 检索接口可能连续超时。只在超时后尝试一次同站 GET，详情仍按 ID 读取。
    return Request("https://api.bgm.tv/search/subject/" + EncodeQuery(query) +
                   "?type=4&responseGroup=medium&max_results=8");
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
    if (f["released"].empty())
    {
        f["released"] = Text(data, "air_date");
    }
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
    const auto result = BangumiRequest(query, exact);
    Subjects matches;
    if (exact)
    {
        matches.push_back(Bangumi(result));
        return matches;
    }
    // 旧搜索在无匹配时可能只给出结果数，省略 list。
    if (Field(result, "results") == 0)
    {
        return matches;
    }
    for (const auto& item : result.at(result.contains("list") ? "list" : "data"))
    {
        matches.push_back(Bangumi(item));
    }
    return matches;
}
} // namespace atri::sources
