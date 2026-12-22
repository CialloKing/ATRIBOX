#include "provider.hpp"

namespace atri::sources
{
namespace
{
Subject Vndb(const Json& data)
{
    Subject result;
    result.external_id = Text(data, "id");
    auto& f = result.fields;
    f["original"] = Text(data, "title");
    f["released"] = Text(data, "released");
    f["description"] = Text(data, "description");
    f["cover"] = Text(Field(data, "image"), "url");
    f["developer"] = Lines(Field(data, "developers"));
    f["rating"] = Text(data, "rating");
    f["tags"] = Lines(Field(data, "tags"));
    f["aliases"] = Lines(Field(data, "titles"), "title");
    for (const auto& title : Field(data, "titles"))
    {
        const auto lang = Text(title, "lang");
        if (Field(title, "main") == true)
        {
            f["original"] = Text(title, "title");
        }
        if (lang == "zh-Hans" || lang == "en" || (lang == "zh-Hant" && f["name_cn"].empty()))
        {
            f[lang == "en" ? "english" : "name_cn"] = Text(title, "title");
        }
    }
    return result;
}
} // namespace

Subjects LookupVndb(const std::string& query, bool exact, MetadataLanguage)
{
    Subjects matches;
    Json body;
    body["filters"].push_back(exact ? "id" : "search");
    body["filters"].push_back("=");
    body["filters"].push_back(query);
    body["fields"] = "title,titles{lang,title,main},released,developers.name,description,rating,"
                     "image.url,tags.name";
    body["results"] = 8;
    const auto result = Request("https://api.vndb.org/kana/vn", body);
    for (const auto& item : result.at("results"))
    {
        matches.push_back(Vndb(item));
    }
    return matches;
}
} // namespace atri::sources
