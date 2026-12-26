#pragma once

#include "core/export.hpp"

#include "application/metadata.hpp"

#include <filesystem>
#include <string_view>

namespace atri
{
enum class Evidence
{
    Unknown,
    Same,
    Different,
    Ambiguous
};

struct MatchEvidence
{
    Evidence reference = Evidence::Unknown;
    Evidence title = Evidence::Unknown;
    Evidence developer = Evidence::Unknown;
    Evidence release = Evidence::Unknown;
    bool differentEdition = false;
    bool differentOriginal = false;
    bool ConsistentTitle() const
    {
        return title == Evidence::Same && !differentOriginal && !differentEdition &&
               developer != Evidence::Different && release != Evidence::Different &&
               reference != Evidence::Different && reference != Evidence::Ambiguous;
    }
    ATRIBOX_API int Rank() const;
};

ATRIBOX_API MatchEvidence CompareSubjects(const Subject& selected, const Subject& candidate);

struct RecognizedTitles
{
    std::string local;
    std::vector<std::string> search;
};

bool HasChineseName(std::string_view name);
RecognizedTitles RecognizeTitles(const std::filesystem::path& program, const std::filesystem::path& selected,
                                 const std::filesystem::path& folder, const std::string& steamTitle = {},
                                 const std::filesystem::path& scanRoot = {});
ATRIBOX_API std::vector<std::string> SuggestTitles(const std::filesystem::path& program,
                                                   const std::filesystem::path& selected,
                                                   const std::filesystem::path& folder = {});
// 联网预览时才读取已选程序的版本信息，普通目录扫描和监听不必逐个读取。
ATRIBOX_API std::vector<std::string> SuggestScanTitles(const std::filesystem::path& program,
                                                       const std::string& steamTitle = {},
                                                       const std::filesystem::path& scanRoot = {});
ATRIBOX_API std::optional<std::size_t> UniqueTitleMatch(const Subjects& matches, const std::string& title);
} // namespace atri
