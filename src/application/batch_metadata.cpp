#include "application/batch_metadata.hpp"
#include "application/accounts.hpp"
#include "application/sources.hpp"

#include <algorithm>

namespace atri
{
bool BatchSourceAvailable(const std::string& site)
{
    if (site == "ymgal")
    {
        return false;
    }
    if (site == "touchgal")
    {
        return accounts::Status(accounts::Service::TouchGal).valid;
    }
    return std::ranges::any_of(MetadataSources(),
                               [&](const auto& source)
                               {
                                   return source.key == site;
                               });
}

Result<Subjects> BatchLookup(const Library& library, const BatchQuery& query,
                             const MetadataRequests& requests)
{
    if (!BatchSourceAvailable(query.site))
    {
        return Error(5, "BATCH_SOURCE_UNAVAILABLE", "该来源不允许批量访问或凭据不可用");
    }
    if (!query.game.empty())
    {
        // 排队时作品可能被隐藏或修改。标题检索、条目详情均在发请求前独立复核。
        const auto game = library.Show(query.game, query.revision);
        if (const auto* error = std::get_if<Error>(&game))
        {
            return *error;
        }
    }
    if (query.external_id.empty())
    {
        if (query.title.empty() || query.title.find_first_of("\\/\r\n") != query.title.npos ||
            query.title.find('\0') != query.title.npos)
        {
            return Error(2, "INVALID_QUERY", "请使用作品标题，批量检索不能发送路径");
        }
        return requests.search(query.site, TitleQuery(query.site, query.title));
    }
    if (!ValidExternalId(query.site, query.external_id))
    {
        return Error(2, "INVALID_EXTERNAL_ID", "请核对条目 ID");
    }
    auto result = requests.fetch(query.site, query.external_id);
    if (const auto* error = std::get_if<Error>(&result))
    {
        return *error;
    }
    auto& subject = std::get<Subject>(result);
    if (subject.source != query.site || subject.external_id != query.external_id)
    {
        return Error(11, "INVALID_RESPONSE", "返回的来源或条目 ID 不匹配");
    }
    return Subjects(1, std::move(subject));
}

const std::vector<std::string>& FillFields()
{
    // clang-format off
    static const std::vector<std::string> fields =
    {
        "cover", "description", "name_cn", "english", "developer", "tags"
    };
    // clang-format on
    return fields;
}

Subjects SelectFill(const Metadata& current, const Subjects& subjects, const std::set<std::string>& fields,
                    bool missingOnly)
{
    Subjects result;
    for (const auto& subject : subjects)
    {
        Subject patch(subject.source, subject.external_id);
        for (const auto& key : FillFields())
        {
            if (!fields.contains(key) || !subject.fields.contains(key))
            {
                continue;
            }
            const auto& value = subject.fields.at(key);
            const auto saved = current.fields.find(key);
            if (value.find_first_not_of(" \t\r\n") == value.npos ||
                (saved != current.fields.end() &&
                 (missingOnly || saved->second.locked || saved->second.source == "manual")))
            {
                continue;
            }
            if (const auto it = current.alternatives.find(key); it != current.alternatives.end())
            {
                const auto& values = it->second;
                if (values.contains("manual") ||
                    (values.contains(subject.source) && values.at(subject.source) == value))
                {
                    continue;
                }
            }
            patch.fields.emplace(key, value);
        }
        // 没有可写字段时不创建单独的绑定，也不增加修订号。
        if (!patch.fields.empty())
        {
            result.push_back(std::move(patch));
        }
    }
    return result;
}
} // namespace atri
