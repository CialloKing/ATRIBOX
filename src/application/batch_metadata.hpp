#pragma once

#include "application/library.hpp"

#include <functional>

namespace atri
{
// 请求按值交给工作线程，预览和测试都不需要引用窗口。
struct MetadataRequests
{
    std::function<decltype(SearchSubjects)> search = SearchSubjects;
    std::function<decltype(FetchSubject)> fetch = FetchSubject;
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

bool BatchSourceAvailable(const std::string& site);
Result<Subjects> BatchLookup(const Library& library, const BatchQuery& query,
                             const MetadataRequests& requests);
const std::vector<std::string>& FillFields();
Subjects SelectFill(const Metadata& current, const Subjects& subjects, const std::set<std::string>& fields,
                    bool missingOnly);
} // namespace atri
