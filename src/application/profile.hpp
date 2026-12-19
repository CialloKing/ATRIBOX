#pragma once

#include "core/result.hpp"

#include <filesystem>
#include <optional>

namespace atri
{
Result<std::filesystem::path> DataDirectory(const std::optional<std::filesystem::path>& requested);
} // namespace atri
