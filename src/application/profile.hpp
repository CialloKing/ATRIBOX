#pragma once

#include "core/export.hpp"

#include "core/result.hpp"

#include <filesystem>
#include <optional>

namespace atri
{
ATRIBOX_API Result<std::filesystem::path> DataDirectory(
    const std::optional<std::filesystem::path>& requested);
} // namespace atri
