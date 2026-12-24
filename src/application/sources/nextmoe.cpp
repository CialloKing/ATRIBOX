#include "application/oauth.hpp"
#include "provider.hpp"

namespace atri::sources
{
namespace
{
const std::string works = "https://api.nextmoe.dev/v2/catalog/works";

std::string Rating(const Json& item, const char* source)
{
    for (const auto& rating : Field(item, "ratings"))
    {
        if (Text(rating, "source") == source && Field(rating, "vote_count") > 0)
        {
            return Text(rating, "score");
        }
    }
    return "";
}

std::string Localized(const Json& item, const char* language)
{
    return Text(Field(Field(item, "localized"), language), "value");
}

void ReadTitles(Fields& fields, const Json& item)
{
    fields["original"] = Text(item, "display_name");
    fields["name_cn"] = Localized(item, "zh-Hans");
    if (fields["name_cn"].empty())
    {
        fields["name_cn"] = Localized(item, "zh-Hant");
    }
    fields["english"] = Localized(item, "en");
}

std::string Description(const Json& item, const char* preferred)
{
    std::string fallback;
    for (const auto& intro : Field(item, "intros"))
    {
        const auto lang = Text(intro, "lang");
        auto value = Text(intro, "value");
        if (value.empty())
        {
            continue;
        }
        if (Field(intro, "is_machine") == true)
        {
            const auto marker = lang == "en"   ? "(Machine translation)"
                                : lang == "ja" ? "（機械翻訳）"
                                               : "（机器翻译）";
            value = marker + std::string("\n") + value;
        }
        if (lang == preferred)
        {
            return value;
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

void References(Subject& subject, const Json& item)
{
    for (const auto& ref : Field(item, "refs"))
    {
        const auto source = Text(ref, "source");
        const auto id = Text(ref, "external_id");
        // 同一目录条目可同时列出 VNDB 作品号、发行号和多个商店版本。
        AddReference(subject, source == "vndb" && id.starts_with('r') ? "vndb-release" : source, id);
    }
}

Subject NextMoe(const Json& item, MetadataLanguage language)
{
    Subject result;
    if (Text(item, "medium") != "galgame")
    {
        return result;
    }
    result.external_id = Text(item, "id");
    References(result, item);
    auto& f = result.fields;
    ReadTitles(f, item);
    f["released"] = Text(item, "release_date");
    f["cover"] = Cover(item);
    const auto preferred = language == MetadataLanguage::English    ? "en"
                           : language == MetadataLanguage::Japanese ? "ja"
                                                                    : "zh-Hans";
    f["description"] = Description(item, preferred);
    f["rating"] = Rating(item, "nextmoe");
    for (const auto& relation : Field(item, "relations"))
    {
        const auto& work = Field(relation, "work");
        if (Text(work, "medium") == "galgame")
        {
            AppendLine(f["related"], Text(work, "display_name"));
        }
    }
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
            const auto name = Localized(role, preferred);
            AddCharacter(f, name.empty() ? Text(role, "display_name") : name,
                         Lines(Field(role, "voices"), "display_name"));
        }
    }
    return result;
}
} // namespace

Subjects LookupNextMoe(const std::string& query, bool exact, MetadataLanguage language)
{
    Subjects matches;
    const auto headers = oauth::Headers(oauth::Site::NextMoe);
    if (exact)
    {
        const auto item =
            Request(works + "/" + query +
                        "?include=refs,titles,intros,companies,tags,characters,covers,relations,ratings",
                    nullptr, headers);
        matches.push_back(NextMoe(item, language));
    }
    else
    {
        const auto result = Request(works + "?q=" + EncodeQuery(query) +
                                        "&medium=galgame&limit=8&include=refs,titles,companies",
                                    nullptr, headers);
        for (const auto& item : result.at("items"))
        {
            matches.push_back(NextMoe(item, language));
        }
    }
    return matches;
}

Subjects LookupErogameScape(const std::string& query, bool exact, MetadataLanguage)
{
    const auto filter =
        exact ? "refs=erogamescape:" + query : "q=" + EncodeQuery(query) + "&medium=galgame&limit=24";
    const auto result = Request(works + "?" + filter + "&include=refs,ratings,titles", nullptr,
                                oauth::Headers(oauth::Site::NextMoe));
    Subjects matches;
    for (const auto& item : result.at("items"))
    {
        if (Text(item, "medium") != "galgame")
        {
            continue;
        }
        // 目录中的评分属于作品，不能把一个汇总分分配给多个批评空间版本。
        std::string id;
        for (const auto& ref : Field(item, "refs"))
        {
            if (Text(ref, "source") == "erogamescape")
            {
                if (!id.empty())
                {
                    id.clear();
                    break;
                }
                id = Text(ref, "external_id");
            }
        }
        const auto score = Rating(item, "erogamescape");
        if (!id.empty() && !score.empty())
        {
            auto& match = matches.emplace_back();
            match.external_id = id;
            References(match, item);
            const auto work = Text(item, "id");
            if (ValidExternalId("nextmoe", work))
            {
                match.references["nextmoe"] = work;
            }
            ReadTitles(match.fields, item);
            match.fields["rating"] = score;
            if (matches.size() == 8)
            {
                break;
            }
        }
    }
    return matches;
}
} // namespace atri::sources
