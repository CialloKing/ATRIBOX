#pragma once

#include "core/export.hpp"

#include <string>
#include <variant>

namespace atri
{
// CLI、桌面程序和核心库之间会传递该异常。导出类型信息，保证各平台共享库边界上的异常匹配一致。
struct ATRIBOX_TYPE_API Error
{
    int exit_code;
    std::string code;
    std::string message;
    bool retryable = false;
};

template <typename T> using Result = std::variant<T, Error>;
} // namespace atri
