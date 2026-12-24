#include "application/accounts.hpp"
#include "application/sources.hpp"
#include "provider.hpp"

#include <set>

namespace atri::sources
{
namespace
{
void ReadTitles(Fields& fields, const Json& data, const char* key)
{
    fields["original"] = Text(data, "title");
    for (const auto& item : Field(data, key))
    {
        const auto title = Text(item, "title");
        if (title.empty())
        {
            continue;
        }
        AppendLine(fields["aliases"], title);
        const auto lang = Text(item, "lang");
        if (Field(item, "main") == true)
        {
            fields["original"] = title;
        }
        if (lang == "zh-Hans" || lang == "en" || (lang == "zh-Hant" && fields["name_cn"].empty()))
        {
            fields[lang == "en" ? "english" : "name_cn"] = title;
        }
    }
}

void ReadCast(Fields& fields, const Json& data)
{
    std::map<std::string, std::set<std::string>> cast;
    std::set<std::string> portraits;
    for (const auto& role : Field(data, "va"))
    {
        const auto& character = Field(role, "character");
        auto name = Text(character, "original");
        if (name.empty())
        {
            name = Text(character, "name");
        }
        if (name.empty() || name.find_first_of("\r\n\t") != name.npos)
        {
            continue;
        }
        auto& actors = cast[name];
        const auto voice = Text(Field(role, "staff"), "name");
        if (!voice.empty())
        {
            actors.insert(voice);
        }
        const auto& image = Field(character, "image");
        const auto url = Text(image, "url");
        if (Field(image, "sexual") == 0 && Field(image, "violence") == 0 && ValidPortraitUrl(url))
        {
            portraits.insert(name + "\t" + url);
        }
    }
    for (const auto& [name, actors] : cast)
    {
        std::string voices;
        for (const auto& actor : actors)
        {
            AppendLine(voices, actor);
        }
        AddCharacter(fields, name, voices);
    }
    for (const auto& portrait : portraits)
    {
        AppendLine(fields["portraits"], portrait);
    }
}

Subject Vndb(const Json& data)
{
    Subject result;
    result.external_id = Text(data, "id");
    auto& f = result.fields;
    ReadTitles(f, data, "titles");
    f["released"] = Text(data, "released");
    f["description"] = Text(data, "description");
    f["cover"] = Text(Field(data, "image"), "url");
    f["developer"] = Lines(Field(data, "developers"));
    f["rating"] = Text(data, "rating");
    f["tags"] = Lines(Field(data, "tags"));
    AppendLine(f["aliases"], Lines(Field(data, "aliases")));
    ReadCast(f, data);
    for (const auto& relation : Field(data, "relations"))
    {
        const auto original = Text(relation, "alttitle");
        AppendLine(f["related"], original.empty() ? Text(relation, "title") : original);
    }
    return result;
}

Subject Release(const Json& data)
{
    Subject result;
    result.external_id = Text(data, "id");
    auto& f = result.fields;
    ReadTitles(f, data, "languages");
    f["released"] = Text(data, "released");
    f["edition"] = "VNDB " + result.external_id + " · " + f["original"];
    AppendLine(f["edition"], Lines(Field(data, "platforms")));
    for (const auto& work : Field(data, "vns"))
    {
        const auto id = Text(work, "id");
        if (ValidExternalId("vndb", id))
        {
            AddReference(result, "vndb", id);
            AppendLine(f["edition"], id + " · " + Text(work, "rtype"));
        }
    }
    for (const auto& company : Field(data, "producers"))
    {
        if (Field(company, "developer") == true)
        {
            AppendLine(f["developer"], Text(company, "name"));
        }
    }
    for (const auto& link : Field(data, "extlinks"))
    {
        if (Text(link, "name") == "steam")
        {
            AddReference(result, "steam", Text(link, "id"));
        }
    }
    return result;
}

Subjects Lookup(const std::string& query, bool exact, bool release)
{
    Subjects matches;
    Json body;
    body["filters"].push_back(exact ? "id" : "search");
    body["filters"].push_back("=");
    body["filters"].push_back(query);
    std::string fields =
        release ? "id,title,languages{lang,title,main},released,platforms,patch,"
                  "vns{id,rtype},producers{name,developer},extlinks{name,id}"
                : "id,title,titles{lang,title,main},aliases,released,developers.name,description,rating,"
                  "image.url,tags.name";
    if (exact && !release)
    {
        // 只在单部作品详情中取声优关系和图片地址，检索列表不展开人物或请求图片。
        fields +=
            ",relations{title,alttitle},va{staff.name,character{name,original,image{url,sexual,violence}}}";
    }
    body["fields"] = fields;
    body["results"] = 8;
    const auto result =
        Request(release ? "https://api.vndb.org/kana/release" : "https://api.vndb.org/kana/vn", body);
    for (const auto& item : result.at("results"))
    {
        // 补丁本身不能代表所安装的发行版。
        if (release && Field(item, "patch") == true)
        {
            continue;
        }
        matches.push_back(release ? Release(item) : Vndb(item));
    }
    return matches;
}
} // namespace

Subjects LookupVndb(const std::string& query, bool exact, MetadataLanguage)
{
    return Lookup(query, exact, false);
}

Subjects LookupVndbRelease(const std::string& query, bool exact, MetadataLanguage)
{
    return Lookup(query, exact, true);
}
} // namespace atri::sources

namespace atri::accounts
{
Result<AccountInfo> CheckVndb()
{
    try
    {
        // 公开作品和发行版查询不需要个人令牌，仅在用户主动检查账号时发送。
        std::vector<std::string> headers;
        headers.push_back(Authorization(Service::Vndb));
        const auto reply = sources::Request("https://api.vndb.org/kana/authinfo", nullptr, headers);
        const auto id = reply.at("id").get<std::string>();
        const auto name = reply.at("username").get<std::string>();
        const auto permissions = reply.at("permissions").get<std::set<std::string>>();
        if (id.size() > 1 && id.front() == 'u' && id.find_first_not_of("0123456789", 1) == id.npos &&
            !name.empty())
        {
            return AccountInfo(id, name, permissions.contains("listread"), permissions.contains("listwrite"));
        }
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const sources::Json::exception&)
    {
    }
    return Error(11, "INVALID_RESPONSE", "无法核对 VNDB 返回的账号或权限");
}
} // namespace atri::accounts
