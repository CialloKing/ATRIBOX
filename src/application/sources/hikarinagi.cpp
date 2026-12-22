#include "page.hpp"

namespace atri::sources
{
namespace
{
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
