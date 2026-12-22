#include "page.hpp"

#include <pugixml.hpp>

#include <chrono>
#include <sstream>

namespace atri::sources
{
namespace
{
std::string ReleaseDate(const Json& stamp)
{
    // 商店按日本时间标注该版本的上架日。拒绝毫秒时间戳，避免换算溢出。
    using namespace std::chrono;
    if (!stamp.is_number_unsigned() || stamp == 0 || stamp.get<std::uint64_t>() >= 10000000000ULL)
    {
        return "";
    }
    const auto local = sys_seconds(seconds(stamp.get<std::int64_t>())) + hours(9);
    std::ostringstream output;
    output << year_month_day(floor<days>(local));
    return output.str();
}

Subject Detail(const NuxtData& data)
{
    const auto& product = data.Find("product_id", "work_type");
    const auto& type = data.Get(product, "work_type");
    Subject result;
    if (data.Text(type, "work_type_category_id") != "game")
    {
        return result;
    }
    result.external_id = data.Text(product, "product_id");
    auto& f = result.fields;
    f["original"] = data.Text(product, "work_name");
    f["developer"] = data.Text(data.Get(product, "maker"), "maker_name");
    f["description"] = data.Text(product, "short_introduction");
    f["released"] = ReleaseDate(data.Get(product, "release_date"));
    const auto& rating = data.Get(product, "rating");
    if (data.Get(rating, "count") > 0)
    {
        f["rating"] = data.Text(rating, "average");
    }
    const auto url = data.Text(data.Get(product, "image_main"), "original_url");
    f["cover"] = url.starts_with("//") ? "https:" + url : url;
    for (const auto& id : data.Get(product, "genres"))
    {
        AppendLine(f["tags"], data.Text(data.Resolve(id), "genre_name"));
    }
    return result;
}
} // namespace

Subjects LookupDlsite(const std::string& query, bool exact, MetadataLanguage)
{
    const std::string site = "https://www.dlsite.com/";
    Subjects matches;
    if (exact)
    {
        const auto section = query.starts_with("RJ") ? "home" : "soft";
        const NuxtData data(RequestText(site + section + "/work/=/product_id/" + query + ".html"));
        matches.push_back(Detail(data));
        return matches;
    }

    if (query == "." || query == "..")
    {
        throw Error(2, "INVALID_QUERY", "请输入作品名称");
    }
    // 在商店端限定游戏类别，预览时再次核对，避免手输 ID 关联到音声或漫画。
    const auto page =
        RequestText(site + "soft/fsr/=/work_type_category/game/keyword/" + EncodeQuery(query) + "/");
    std::string_view rest(page);
    while (matches.size() < 8)
    {
        const auto link = TakeElement(rest, "<a data-component=\"search-result-title-link\"", "</a>");
        if (link.empty())
        {
            break;
        }
        pugi::xml_document doc;
        if (!doc.load_buffer(link.data(), link.size()))
        {
            continue;
        }
        const auto anchor = doc.child("a");
        const auto id = Between(anchor.attribute("href").value(), "/product_id/", ".html");
        if (ValidExternalId("dlsite", std::string(id)))
        {
            auto& match = matches.emplace_back();
            match.external_id = id;
            match.fields["original"] = anchor.attribute("title").value();
        }
    }
    if (matches.empty() && page.find("id=\"search_hint\"") == page.npos)
    {
        throw Error(11, "INVALID_RESPONSE", "无法读取 DLsite 搜索结果");
    }
    return matches;
}
} // namespace atri::sources
