#pragma once

#include "core/result.hpp"

#include <filesystem>

namespace atri
{
// 空路径表示非便携模式，调用者沿用平台默认值。
const Result<std::filesystem::path>& PortableRoot();
ATRIBOX_API Result<std::filesystem::path> PortableTempDirectory();
} // namespace atri
