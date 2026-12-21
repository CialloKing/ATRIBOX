#include "provider.hpp"

namespace atri::sources
{
Json Request(const std::string& url, const Json& body, const std::vector<std::string>& headers)
{
    auto result = PublicRequest(url, body.is_null() ? "" : body.dump(), headers);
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

void AppendLine(std::string& text, const std::string& line)
{
    if (!line.empty())
    {
        if (!text.empty())
        {
            text += '\n';
        }
        text += line;
    }
}

void AddCharacter(Fields& fields, const std::string& name, const std::string& voice)
{
    if (!name.empty())
    {
        AppendLine(fields["characters"], name);
        if (!voice.empty())
        {
            AppendLine(fields["cast"], name + " · " + voice);
        }
    }
}

std::string Lines(const Json& values, const char* key)
{
    std::string output;
    for (const auto& item : values)
    {
        AppendLine(output, item.is_string() ? item.get<std::string>() : Text(item, key));
    }
    return output;
}
} // namespace atri::sources
