#include "page.hpp"

namespace atri::sources
{
std::string_view Between(std::string_view page, std::string_view start, std::string_view end)
{
    const auto pos = page.find(start);
    if (pos == page.npos)
    {
        return "";
    }
    page.remove_prefix(pos + start.size());
    const auto stop = page.find(end);
    return stop == page.npos ? "" : page.substr(0, stop);
}

// 只提取已知的独立片段。外层 HTML 可能含有非 XML 标签或脚本。
std::string_view TakeElement(std::string_view& page, std::string_view start, std::string_view end)
{
    const auto pos = page.find(start);
    if (pos == page.npos)
    {
        return "";
    }
    const auto stop = page.find(end, pos + start.size());
    if (stop == page.npos)
    {
        throw Error(11, "INVALID_RESPONSE", "资料页面不完整");
    }
    const auto element = page.substr(pos, stop + end.size() - pos);
    page.remove_prefix(stop + end.size());
    return element;
}

NuxtData::NuxtData(std::string_view page)
{
    const auto payload = Between(page, "id=\"__NUXT_DATA__\"", "</script>");
    const auto start = payload.find('>');
    if (start == payload.npos)
    {
        throw Error(11, "INVALID_RESPONSE", "页面缺少作品数据");
    }
    rows_ = Json::parse(payload.substr(start + 1));
    if (!rows_.is_array())
    {
        throw Error(11, "INVALID_RESPONSE", "无法读取页面数据表");
    }
}

const Json& NuxtData::Find(const char* first, const char* second) const
{
    for (const auto& row : rows_)
    {
        if (row.contains(first) && row.contains(second))
        {
            return row;
        }
    }
    throw Error(11, "INVALID_RESPONSE", "页面未返回预期的作品资料");
}

const Json& NuxtData::Resolve(const Json& ref) const
{
    static const Json empty;
    // 负数是 Nuxt 的空值等特殊标记，不能用作下标。
    if (!ref.is_number_unsigned() || ref.get<std::uint64_t>() >= rows_.size())
    {
        return empty;
    }
    return rows_.at(ref.get<std::size_t>());
}

const Json& NuxtData::Get(const Json& item, const char* key) const
{
    return Resolve(Field(item, key));
}

std::string NuxtData::Text(const Json& item, const char* key) const
{
    return sources::Text(Get(item, key));
}
} // namespace atri::sources
