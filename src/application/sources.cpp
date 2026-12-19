#include "application/metadata.hpp"
#include "platform/http.hpp"

#include <nlohmann/json.hpp>

namespace atri
{
namespace
{
using Json = nlohmann::json;

Json Request(const std::string& url, const Json& body = nullptr)
{
    auto result = PublicRequest(url, body.is_null() ? "" : body.dump());
    if (auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    return Json::parse(std::get<std::string>(result));
}

// 公开接口存在空值和可选字段，避免将 JSON 的 null 字面量当成资料。
const Json& Field(const Json& item, const char* key)
{
    static const Json empty;
    const auto it = item.find(key);
    return it == item.end() ? empty : *it;
}

std::string Text(const Json& item, const char* key)
{
    const auto& value = Field(item, key);
    return value.is_number() ? value.dump() : value.is_string() ? value.get<std::string>() : "";
}

std::string Lines(const Json& values, const char* key = "name")
{
    std::string output;
    for (const auto& item : values)
    {
        const auto value = item.is_string() ? item.get<std::string>() : Text(item, key);
        if (!value.empty())
        {
            output += (output.empty() ? "" : "\n") + value;
        }
    }
    return output;
}

Subject Bangumi(const Json& data)
{
    Subject result("bangumi", Text(data, "id"));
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

Subject Vndb(const Json& data)
{
    Subject result("vndb", Text(data, "id"));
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

Subject Steam(const Json& data, bool exact)
{
    Subject result("steam", Text(data, exact ? "steam_appid" : "id"));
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

Result<Subjects> Lookup(const std::string& source, const std::string& query, bool exact)
{
    if (query.find_first_not_of(" \t\r\n") == std::string::npos || query.size() > 512 ||
        query.find('\0') != std::string::npos)
    {
        return Error(2, "INVALID_QUERY", "请输入有效的检索词");
    }
    Subjects matches;
    auto collect = [&](Subject item)
    {
        std::erase_if(item.fields,
                      [](const auto& entry)
                      {
                          return entry.second.empty();
                      });
        if (ValidExternalId(source, item.external_id) && (!exact || query == item.external_id) &&
            (item.fields.contains("original") || item.fields.contains("name_cn")))
        {
            matches.push_back(std::move(item));
        }
    };
    try
    {
        if (source == "bangumi" && exact)
        {
            collect(Bangumi(Request("https://api.bgm.tv/v0/subjects/" + query)));
        }
        else if (source == "bangumi")
        {
            Json body;
            body["keyword"] = query;
            body["filter"]["type"].push_back(4);
            const auto result = Request("https://api.bgm.tv/v0/search/subjects?limit=8", body);
            for (const auto& item : result.at("data"))
            {
                collect(Bangumi(item));
            }
        }
        else if (source == "vndb")
        {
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
                collect(Vndb(item));
            }
        }
        else if (source == "steam" && exact)
        {
            const auto result =
                Request("https://store.steampowered.com/api/appdetails?appids=" + query + "&l=schinese");
            if (result.at(query).at("success") == true)
            {
                collect(Steam(result.at(query).at("data"), true));
            }
        }
        else if (source == "steam")
        {
            const auto result =
                Request("https://store.steampowered.com/api/storesearch/?term=" + EncodeQuery(query) +
                        "&l=schinese&cc=CN");
            for (const auto& item : result.at("items"))
            {
                collect(Steam(item, false));
            }
        }
        else
        {
            return Error(2, "INVALID_SOURCE", "请选择 bangumi、vndb 或 steam");
        }
        return matches;
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const Json::exception&)
    {
        return Error(11, "INVALID_RESPONSE", "无法解析资料，未修改本地记录");
    }
}
} // namespace

Result<Subjects> SearchSubjects(const std::string& source, const std::string& query)
{
    return Lookup(source, query, false);
}

Result<std::string> FetchCover(const std::string& url)
{
    // 数据源和手工字段都不是任意地址的下载许可。
    if (url.starts_with("https://lain.bgm.tv/pic/cover/") || url.starts_with("https://t.vndb.org/cv/") ||
        url.starts_with("https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/") ||
        url.starts_with("https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/"))
    {
        return PublicRequest(url);
    }
    return Error(5, "UNSUPPORTED_IMAGE_SOURCE", "仅支持从已知的资料站点下载封面");
}

Result<Subject> FetchSubject(const std::string& source, const std::string& externalId)
{
    // 仅把规范的站点 ID 拼入固定端点，禁止候选项提供请求地址。
    if (!ValidExternalId(source, externalId))
    {
        return Error(2, "INVALID_EXTERNAL_ID", "资料来源或外部 ID 无效");
    }
    auto result = Lookup(source, externalId, true);
    if (const auto* error = std::get_if<Error>(&result))
    {
        return *error;
    }
    auto& list = std::get<Subjects>(result);
    if (list.size() != 1)
    {
        return Error(3, "SUBJECT_NOT_FOUND", "数据源没有返回对应的游戏条目");
    }
    return std::move(list.front());
}
} // namespace atri
