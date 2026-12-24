#pragma once

#include "core/export.hpp"

#include "application/library.hpp"

#include <functional>

namespace atri
{
// 请求按值交给工作线程，预览和测试都不需要引用窗口。
struct MetadataRequests
{
    explicit MetadataRequests(MetadataLanguage preference = MetadataLanguage::Default) : language(preference)
    {
    }

    const MetadataLanguage language;
    std::function<Result<Subjects>(const std::string&, const std::string&)> search =
        [preference = language](const auto& site, const auto& term)
    {
        return SearchSubjects(site, term, preference);
    };
    std::function<Result<Subject>(const std::string&, const std::string&)> fetch =
        [preference = language](const auto& site, const auto& id)
    {
        return FetchSubject(site, id, preference);
    };
    std::function<decltype(FetchCover)> cover = FetchCover;
};

struct BatchQuery
{
    std::string site;
    std::string title;
    std::string game;
    std::int64_t revision = 0;
    std::string external_id;
};

ATRIBOX_API bool BatchSourceAvailable(const std::string& site);
ATRIBOX_API Result<Subjects> BatchLookup(const Library& library, const BatchQuery& query,
                                         const MetadataRequests& requests);
// 同步可由无界面进程完成。桌面逐部消费待办，图片解码与缩放留给现有的展示层。
ATRIBOX_API std::vector<std::string> PendingMetadata(const Library& library);
ATRIBOX_API Result<std::string> FillSyncedMetadata(
    const Library& library, const std::string& ticket, const MetadataRequests& requests,
    const std::function<std::string(const std::string&)>& toPng);
ATRIBOX_API const std::vector<std::string>& FillFields();
ATRIBOX_API Subjects SelectFill(const Metadata& current, const Subjects& subjects,
                                const std::set<std::string>& fields, bool missingOnly);
} // namespace atri
