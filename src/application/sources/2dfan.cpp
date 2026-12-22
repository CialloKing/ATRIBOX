#include "page.hpp"

#include <pugixml.hpp>

namespace atri::sources
{
namespace
{
// 采用 2DFan 官方域名发布页列出的备用站点，详情和搜索均为公开页面。
const std::string site = "https://acgfan.top";

pugi::xml_document Fragment(std::string_view html, std::string_view start, std::string_view end)
{
    const auto part = TakeElement(html, start, end);
    pugi::xml_document doc;
    if (!doc.load_buffer(part.data(), part.size()))
    {
        doc.reset();
    }
    return doc;
}

Subject Detail(std::string_view page)
{
    Subject result;
    result.external_id = Between(page, "<link rel=\"canonical\" href=\"" + site + "/subjects/", "\"");
    auto& f = result.fields;
    const auto title = Fragment(page, "<h1 class=\"subject-title\"", "</h1>");
    f["original"] = title.child("h1").child_value();
    if (result.external_id.empty() || f["original"].empty())
    {
        throw Error(11, "INVALID_RESPONSE", "无法核对 2DFan 条目");
    }
    const auto image = Fragment(page, "<img class=\"subject-cover-img\"", "/>");
    f["cover"] = image.child("img").attribute("src").value();
    f["rating"] = Between(page, "<span class=\"rating-score\">", "</span>");

    const auto list = Fragment(page, "<dl class=\"subject-meta-list\"", "</dl>");
    for (const auto row : list.child("dl").children("div"))
    {
        const std::string_view label = row.child_value("dt");
        const auto value = row.child("dd");
        if (label == "发售日期")
        {
            f["released"] = value.child_value();
        }
        else if (label == "品牌" || label == "声优")
        {
            for (const auto link : value.children("a"))
            {
                AppendLine(f[label == "品牌" ? "developer" : "cast"], link.child_value());
            }
        }
    }
    const auto tags = Fragment(page, "<div class=\"subject-tags-inline\"", "</div>");
    for (const auto tag : tags.child("div").children("a"))
    {
        AppendLine(f["tags"], tag.child_value());
    }
    // 只取游戏介绍正文，避免混入下方的用户评论。
    const auto intro = Fragment(page, "<div class=\"intro-content\"", "</div>");
    for (const auto paragraph : intro.child("div").children("p"))
    {
        AppendLine(f["description"], paragraph.child_value());
    }
    return result;
}
} // namespace

Subjects LookupTwoDFan(const std::string& query, bool exact, MetadataLanguage)
{
    Subjects matches;
    if (exact)
    {
        matches.push_back(Detail(RequestText(site + "/subjects/" + query)));
        return matches;
    }
    const auto page = RequestText(site + "/search?keyword=" + EncodeQuery(query));
    std::string_view rest(page);
    while (matches.size() < 8)
    {
        const auto title = TakeElement(rest, "<h3 class=\"subject-card-title\"", "</h3>");
        if (title.empty())
        {
            break;
        }
        pugi::xml_document doc;
        if (!doc.load_buffer(title.data(), title.size()))
        {
            continue;
        }
        const auto link = doc.child("h3").child("a");
        const std::string_view url = link.attribute("href").value();
        constexpr std::string_view prefix = "/subjects/";
        if (url.starts_with(prefix))
        {
            auto& match = matches.emplace_back();
            match.external_id = url.substr(prefix.size());
            match.fields["original"] = link.child_value();
        }
    }
    if (matches.empty() && page.find("class=\"subject-list-empty\"") == page.npos)
    {
        throw Error(11, "INVALID_RESPONSE", "无法读取 2DFan 搜索结果");
    }
    return matches;
}
} // namespace atri::sources
