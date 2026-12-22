#include "provider.hpp"

namespace atri::sources
{
namespace
{
Subject Steam(const Json& data, bool exact)
{
    Subject result;
    result.external_id = Text(data, exact ? "steam_appid" : "id");
    if (Text(data, "type") != (exact ? "game" : "app"))
    {
        return result;
    }
    auto& f = result.fields;
    f["original"] = Text(data, "name");
    // 商店条目是发行线索。这里不创建本机安装实例，也不更改通过 Steam 启动的设置。
    f["edition"] = "Steam · AppID " + result.external_id;
    f["cover"] = Text(data, exact ? "header_image" : "tiny_image");
    f["developer"] = Lines(Field(data, "developers"));
    f["released"] = Text(Field(data, "release_date"), "date");
    f["description"] = Text(data, "short_description");
    // 商店详情附带的是 Metacritic 媒体评分，不能把推荐数或好评比例填入同一字段。
    const auto& score = Field(Field(data, "metacritic"), "score");
    if (score.is_number_integer() && score > 0 && score <= 100)
    {
        f["rating"] = Text(score);
    }
    f["background"] = Text(data, "background");
    f["tags"] = Lines(Field(data, "genres"), "description");
    return result;
}
} // namespace

Subjects LookupSteam(const std::string& query, bool exact, MetadataLanguage language)
{
    Subjects matches;
    // 资料语言只选择返回文本，保留原来的商店地区和未指定偏好时的简中请求。
    const auto locale = language == MetadataLanguage::English    ? "english"
                        : language == MetadataLanguage::Japanese ? "japanese"
                                                                 : "schinese";
    if (exact)
    {
        const auto result =
            Request("https://store.steampowered.com/api/appdetails?appids=" + query + "&l=" + locale);
        if (result.at(query).at("success") == true)
        {
            matches.push_back(Steam(result.at(query).at("data"), true));
        }
    }
    else
    {
        const auto result =
            Request("https://store.steampowered.com/api/storesearch/?term=" + EncodeQuery(query) +
                    "&l=" + locale + "&cc=CN");
        for (const auto& item : result.at("items"))
        {
            matches.push_back(Steam(item, false));
        }
    }
    return matches;
}
} // namespace atri::sources
