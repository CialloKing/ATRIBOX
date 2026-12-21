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
    f["cover"] = Text(data, exact ? "header_image" : "tiny_image");
    f["developer"] = Lines(Field(data, "developers"));
    f["released"] = Text(Field(data, "release_date"), "date");
    f["description"] = Text(data, "short_description");
    f["background"] = Text(data, "background");
    f["tags"] = Lines(Field(data, "genres"), "description");
    return result;
}
} // namespace

Subjects LookupSteam(const std::string& query, bool exact)
{
    Subjects matches;
    if (exact)
    {
        const auto result =
            Request("https://store.steampowered.com/api/appdetails?appids=" + query + "&l=schinese");
        if (result.at(query).at("success") == true)
        {
            matches.push_back(Steam(result.at(query).at("data"), true));
        }
    }
    else
    {
        const auto result =
            Request("https://store.steampowered.com/api/storesearch/?term=" + EncodeQuery(query) +
                    "&l=schinese&cc=CN");
        for (const auto& item : result.at("items"))
        {
            matches.push_back(Steam(item, false));
        }
    }
    return matches;
}
} // namespace atri::sources
