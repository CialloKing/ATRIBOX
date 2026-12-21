#include "provider.hpp"

namespace atri::sources
{
namespace
{
std::string Localized(const Json& item, const char* language)
{
    return Text(Field(Field(item, "localized"), language), "value");
}

std::string Description(const Json& item)
{
    std::string fallback;
    for (const auto& intro : Field(item, "intros"))
    {
        const auto lang = Text(intro, "lang");
        const auto value = Text(intro, "value");
        if (value.empty())
        {
            continue;
        }
        if (lang == "zh-Hans")
        {
            return Field(intro, "is_machine") == true ? "（机器翻译）\n" + value : value;
        }
        if (fallback.empty() || lang == Text(item, "olang"))
        {
            fallback = value;
        }
    }
    return fallback;
}

std::string Cover(const Json& item)
{
    // 默认图可能是重绘图。优先用站点收录的非重绘竖版，排除带有内容警告的备选图。
    std::string best;
    int height = 0;
    for (const auto& image : Field(item, "covers"))
    {
        const auto& w = Field(image, "width");
        const auto& h = Field(image, "height");
        if (Text(image, "source") == "ai_redraw" || Text(image, "sexual") != "safe" ||
            (!Field(image, "violence").is_null() && Text(image, "violence") != "safe") ||
            !w.is_number_integer() || !h.is_number_integer() || w > h || h <= height)
        {
            continue;
        }
        const auto url = Text(image, "url");
        if (!url.empty())
        {
            height = h.get<int>();
            best = url;
        }
    }
    if (!best.empty())
    {
        return best;
    }
    const auto& cover = Field(item, "cover");
    return Text(cover, "source") == "ai_redraw" ? "" : Text(cover, "url");
}

Subject NextMoe(const Json& item)
{
    Subject result;
    if (Text(item, "medium") != "galgame")
    {
        return result;
    }
    result.external_id = Text(item, "id");
    auto& f = result.fields;
    f["original"] = Text(item, "display_name");
    f["name_cn"] = Localized(item, "zh-Hans");
    if (f["name_cn"].empty())
    {
        f["name_cn"] = Localized(item, "zh-Hant");
    }
    f["english"] = Localized(item, "en");
    f["released"] = Text(item, "release_date");
    f["cover"] = Cover(item);
    f["description"] = Description(item);
    for (const auto& title : Field(item, "titles"))
    {
        if (Text(title, "title_kind") == "alias")
        {
            AppendLine(f["aliases"], Text(title, "title"));
        }
    }
    for (const auto& company : Field(item, "companies"))
    {
        if (Text(company, "attribution_role") == "developer")
        {
            AppendLine(f["developer"], Text(company, "display_name"));
        }
    }
    for (const auto& tag : Field(item, "tags"))
    {
        if (Text(tag, "spoiler") == "none" && Text(tag, "tier") != "hidden")
        {
            AppendLine(f["tags"], Text(tag, "display_name"));
        }
    }
    for (const auto& role : Field(item, "characters"))
    {
        if (Text(role, "spoiler") == "none")
        {
            const auto name = Localized(role, "zh-Hans");
            AddCharacter(f, name.empty() ? Text(role, "display_name") : name,
                         Lines(Field(role, "voices"), "display_name"));
        }
    }
    return result;
}
} // namespace

Subjects LookupNextMoe(const std::string& query, bool exact)
{
    const std::string works = "https://api.nextmoe.dev/v2/catalog/works";
    Subjects matches;
    if (exact)
    {
        const auto item =
            Request(works + "/" + query + "?include=titles,intros,companies,tags,characters,covers");
        matches.push_back(NextMoe(item));
    }
    else
    {
        const auto result = Request(works + "?q=" + EncodeQuery(query) + "&limit=8&include=titles,companies");
        for (const auto& item : result.at("items"))
        {
            matches.push_back(NextMoe(item));
        }
    }
    return matches;
}
} // namespace atri::sources
