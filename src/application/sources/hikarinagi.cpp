#include "application/oauth.hpp"
#include "page.hpp"

namespace atri::sources
{
namespace
{
std::string Preferred(const Json& value, bool original = false)
{
    const auto title = Text(value, original ? "original" : "chinese");
    return title.empty() ? Text(value, original ? "chinese" : "original") : title;
}

void ReadGame(Subject& result, const Json& game, bool exact)
{
    if (game.at("type") != "GALGAME")
    {
        return;
    }
    result.external_id = Text(game, "id");
    auto& f = result.fields;
    const auto& title = game.at("title");
    f["original"] = Text(title, "original");
    f["name_cn"] = Text(title, "chinese");
    f["english"] = Text(title, "english");
    f["developer"] = Lines(Field(game, exact ? "developers" : "makers"));
    const auto& date = Field(game, exact ? "release" : "date");
    if (Text(date, "precision") == "DAY")
    {
        f["released"] = Text(date, "date");
    }
    const auto readCover = [&](const Json& image)
    {
        if (Field(game, "nsfw") == false && Field(image, "sexual") == 0 && Field(image, "violence") == 0)
        {
            f["cover"] = Text(image, "url");
        }
    };
    if (!exact)
    {
        readCover(Field(game, "cover"));
        return;
    }
    for (const auto& image : Field(game, "covers"))
    {
        readCover(image);
        if (!f["cover"].empty())
        {
            break;
        }
    }
    f["aliases"] = Lines(Field(game, "aliases"));
    f["tags"] = Lines(Field(game, "tags"));
    const auto& rating = Field(game, "rating");
    if (Field(rating, "count") > 0)
    {
        f["rating"] = Text(rating, "average");
    }
}

Subjects Authenticated(const std::string& query, bool exact, MetadataLanguage language,
                       const std::vector<std::string>& headers)
{
    // 开放平台令牌只发给 API 域名，不能附在网站页面或封面请求上。
    const auto get = [&](const std::string& path) -> Json
    {
        auto reply = Request("https://api.hikarinagi.org/v4/" + path, nullptr, headers);
        if (reply.at("success") != true || !reply.at("data").is_object())
        {
            throw Error(11, "INVALID_RESPONSE", "无法读取 Hikarinagi 资料");
        }
        return std::move(reply.at("data"));
    };
    Subjects matches;
    if (!exact)
    {
        const auto data = get("search?q=" + EncodeQuery(query) + "&types=GALGAME&page_size=8");
        for (const auto& item : data.at("items").get_ref<const Json::array_t&>())
        {
            ReadGame(matches.emplace_back(), item, false);
        }
        return matches;
    }
    const auto path = "galgames/" + query;
    const auto game = get(path);
    auto& result = matches.emplace_back();
    ReadGame(result, game, true);
    if (result.external_id != query)
    {
        return matches;
    }
    auto& f = result.fields;
    f["description"] = Preferred(Field(game, "intro"), language == MetadataLanguage::Japanese ||
                                                           language == MetadataLanguage::English);
    const auto cast = get(path + "/characters?spoiler=NONE");
    for (const auto& role : cast.at("items"))
    {
        std::string voices;
        for (const auto& actor : Field(role, "voices"))
        {
            const auto chinese = Text(actor, "chinese_name");
            AppendLine(voices, chinese.empty() ? Text(actor, "name") : chinese);
        }
        AddCharacter(f, Preferred(Field(role, "name")), voices);
    }
    const auto related = get(path + "/relations");
    for (const auto& relation : related.at("items"))
    {
        AppendLine(f["related"], Preferred(Field(Field(relation, "work"), "title"), true));
    }
    return matches;
}

std::string Cover(const NuxtData& data, const Json& media)
{
    const auto path = data.Text(media, "src");
    if (data.Get(media, "nsfw") != false || data.Get(media, "sexual") != 0 ||
        data.Get(media, "violence") != 0 || path.find("..") != path.npos ||
        (!path.starts_with("galgame/") && !path.starts_with("images/")))
    {
        return "";
    }
    return "https://imagesp.yurari.moe/" + path + "?w=560&q=92&f=webp&fit=scale-down";
}

std::string Name(const NuxtData& data, const Json& person)
{
    const auto name = data.Text(person, "trans_name");
    return name.empty() ? data.Text(person, "name") : name;
}

Subject Detail(const NuxtData& data, MetadataLanguage language)
{
    const auto& root = data.Find("galgame", "display");
    const auto& game = data.Get(root, "galgame");
    Subject result;
    if (data.Text(game, "status") != "PUBLISHED")
    {
        return result;
    }
    result.external_id = data.Text(game, "id");
    auto& f = result.fields;
    f["original"] = data.Text(game, "origin_title");
    f["name_cn"] = data.Text(game, "trans_title");
    f["english"] = data.Text(game, "en_title");
    const bool original = language == MetadataLanguage::Japanese || language == MetadataLanguage::English;
    f["description"] = data.Text(game, original ? "origin_intro" : "trans_intro");
    if (f["description"].empty())
    {
        f["description"] = data.Text(game, original ? "trans_intro" : "origin_intro");
    }
    if (data.Get(game, "release_date_tbd") == false && data.Text(game, "release_date_precision") == "DAY")
    {
        f["released"] = data.Text(game, "release_date").substr(0, 10);
    }
    const auto& rating = data.Get(root, "rate_stats");
    if (data.Get(rating, "rated_count") > 0)
    {
        f["rating"] = data.Text(rating, "average");
    }
    for (const auto& id : data.Get(game, "aliases"))
    {
        AppendLine(f["aliases"], Text(data.Resolve(id)));
    }
    for (const auto& id : data.Get(game, "covers"))
    {
        f["cover"] = Cover(data, data.Get(data.Resolve(id), "media"));
        if (!f["cover"].empty())
        {
            break;
        }
    }
    for (const auto& id : data.Get(data.Get(root, "display"), "brands"))
    {
        const auto& brand = data.Resolve(id);
        if (data.Text(brand, "code") == "DEVELOPER")
        {
            AppendLine(f["developer"], data.Text(brand, "text"));
        }
    }
    for (const auto& id : data.Get(root, "tags"))
    {
        const auto& tag = data.Get(data.Resolve(id), "tag");
        if (data.Get(tag, "spoiler") == false)
        {
            AppendLine(f["tags"], data.Text(tag, "name"));
        }
    }
    for (const auto& id : data.Get(root, "characters"))
    {
        const auto& role = data.Resolve(id);
        if (data.Get(data.Get(role, "appearance"), "hidden") != false)
        {
            continue;
        }
        std::string voices;
        for (const auto& actor : data.Get(role, "actors"))
        {
            AppendLine(voices, Name(data, data.Resolve(actor)));
        }
        AddCharacter(f, Name(data, data.Get(role, "character")), voices);
    }
    for (const auto& id : data.Get(root, "relations"))
    {
        const auto& target = data.Get(data.Resolve(id), "target_galgame");
        AppendLine(f["related"], data.Text(target, "origin_title"));
    }
    return result;
}
} // namespace

Subjects LookupHikarinagi(const std::string& query, bool exact, MetadataLanguage language)
{
    const auto headers = oauth::Headers(oauth::Site::Hikarinagi);
    if (!headers.empty())
    {
        return Authenticated(query, exact, language, headers);
    }
    const std::string site = "https://www.hikarinagi.org";
    Subjects matches;
    if (exact)
    {
        const NuxtData data(RequestText(site + "/galgames/" + query));
        matches.push_back(Detail(data, language));
        return matches;
    }
    const NuxtData data(RequestText(site + "/search?q=" + EncodeQuery(query) + "&types=galgame"));
    const auto& list = data.Get(data.Find("mode", "list"), "list");
    const auto& items = data.Get(list, "items");
    if (!items.is_array())
    {
        throw Error(11, "INVALID_RESPONSE", "无法读取 Hikarinagi 搜索结果");
    }
    for (const auto& id : items)
    {
        const auto& item = data.Resolve(id);
        if (data.Text(item, "type") == "galgame")
        {
            auto& match = matches.emplace_back();
            match.external_id = data.Text(item, "id");
            match.fields["original"] = data.Text(item, "title");
            match.fields["developer"] = data.Text(item, "developer");
            match.fields["cover"] = Cover(data, data.Get(item, "cover"));
            if (matches.size() == 8)
            {
                break;
            }
        }
    }
    return matches;
}
} // namespace atri::sources
