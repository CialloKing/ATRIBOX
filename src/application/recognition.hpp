#pragma once

#include "application/metadata.hpp"

#include <filesystem>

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
    int Rank() const;
};

MatchEvidence CompareSubjects(const Subject& selected, const Subject& candidate);
std::vector<std::string> SuggestTitles(const std::filesystem::path& program,
                                       const std::filesystem::path& selected,
                                       const std::filesystem::path& folder = {});
std::optional<std::size_t> UniqueTitleMatch(const Subjects& matches, const std::string& title);
} // namespace atri
