#pragma once

#include "application/metadata.hpp"

#include <filesystem>

namespace atri
{
std::vector<std::string> SuggestTitles(const std::filesystem::path& program,
                                       const std::filesystem::path& selected,
                                       const std::filesystem::path& folder = {});
std::optional<std::size_t> UniqueTitleMatch(const Subjects& matches, const std::string& title);
} // namespace atri
