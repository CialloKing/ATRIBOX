#include "provider.hpp"

#include <chrono>
#include <iomanip>
#include <sstream>

namespace atri::sources
{
namespace
{
std::string ReleaseDate(const std::string& time)
{
    // CnGal 将北京时间零点传为前一天的 UTC 16:00，直接截取日期会提前一天。
    using namespace std::chrono;
    std::tm parts = std::tm();
    std::istringstream input(time);
    if (!(input >> std::get_time(&parts, "%Y-%m-%dT%H:%M:%S")))
    {
        return "";
    }
    const auto date = year(parts.tm_year + 1900) / (parts.tm_mon + 1) / parts.tm_mday;
    if (!date.ok() || date.year() < year(1900))
    {
        return "";
    }
    const auto offset = time.ends_with("Z") ? 8 : 0;
    const auto day = sys_days(date) + days((parts.tm_hour + offset) / 24);
    std::ostringstream output;
    output << year_month_day(day);
    return output.str();
}

std::string OriginalImage(const std::string& value)
{
    // 图床有时会重定向到第三方 CDN，优先取其附带的原图，仍须经过注册表的地址检查。
    const auto query = value.find('?');
    if (value.starts_with("https://tucang.cngal.top/api/image/show/") && query != std::string::npos)
    {
        return value.substr(query + 1);
    }
    return value;
}

Subject CnGal(const Json& data, bool exact)
{
    Subject result;
    if (Text(data, "type") != "Game")
    {
        return result;
    }
    result.external_id = Text(data, "id");
    auto& f = result.fields;
    f["name_cn"] = Text(data, "name");
    f["aliases"] = Text(data, "anotherName");
    f["description"] = Text(data, "briefIntroduction");
    f["cover"] = OriginalImage(Text(data, exact ? "mainPicture" : "mainImage"));
    f["background"] = OriginalImage(Text(data, "backgroundPicture"));
    f["developer"] = Lines(Field(data, "productionGroups"), "displayName");
    f["tags"] = Lines(Field(data, "tags"));
    f["released"] = ReleaseDate(Text(data, "publishTime"));
    for (const auto& release : Field(data, "releases"))
    {
        if (Text(release, "type") == "Official")
        {
            const auto date = ReleaseDate(Text(release, "time"));
            if (!date.empty() && (f["released"].empty() || date < f["released"]))
            {
                f["released"] = date;
            }
        }
    }
    for (const auto& role : Field(data, "roles"))
    {
        AddCharacter(f, Text(role, "name"), Text(role, "cv"));
    }
    return result;
}
} // namespace

Subjects LookupCnGal(const std::string& query, bool exact, MetadataLanguage)
{
    Subjects matches;
    if (exact)
    {
        matches.push_back(CnGal(Request("https://api.cngal.org/api/entries/GetEntryView/" + query), true));
        return matches;
    }
    const auto result =
        Request("https://api.cngal.org/api/home/Search?Types=Game&Text=" + EncodeQuery(query));
    for (const auto& item : result.at("pagedResultDto").at("data"))
    {
        matches.push_back(CnGal(Field(item, "entry"), false));
    }
    return matches;
}
} // namespace atri::sources
