#include "provider.hpp"

namespace atri::sources
{
std::string RequestText(const std::string& url, const std::string& body,
                        const std::vector<std::string>& headers)
{
    auto result = PublicRequest(url, body, headers);
    if (auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    return std::move(std::get<std::string>(result));
}

Json Request(const std::string& url, const Json& body, const std::vector<std::string>& headers)
{
    return Json::parse(RequestText(url, body.is_null() ? "" : body.dump(), headers));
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
    return Text(Field(item, key));
}

std::string Text(const Json& value)
{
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

void AddReference(Subject& subject, const std::string& source, const std::string& id)
{
    if (!ValidExternalId(source, id))
    {
        return;
    }
    // 合集可能对应多部作品或多个商店编号。空值保留歧义，不能取其中任意一个自动补查。
    auto [found, inserted] = subject.references.emplace(source, id);
    if (!inserted && found->second != id)
    {
        found->second.clear();
    }
}

void AddCharacter(Fields& fields, const std::string& name, const std::string& voice)
{
    if (!name.empty())
    {
        AppendLine(fields["characters"], name);
        // 同一角色可能有多名声优，逐行重复角色名，避免第二行丢失对应关系。
        std::string_view voices(voice);
        while (!voices.empty())
        {
            const auto end = voices.find('\n');
            if (end != 0)
            {
                AppendLine(fields["cast"], name + " · " + std::string(voices.substr(0, end)));
            }
            if (end == voices.npos)
            {
                break;
            }
            voices.remove_prefix(end + 1);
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
