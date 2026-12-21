#include "provider.hpp"

namespace atri::sources
{
Json Request(const std::string& url, const Json& body)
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

std::string Lines(const Json& values, const char* key)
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
} // namespace atri::sources
