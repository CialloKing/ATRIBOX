#pragma once

#include <string>
#include <variant>

namespace atri
{
struct Error
{
    int exit_code;
    std::string code;
    std::string message;
    bool retryable = false;
};

template <typename T> using Result = std::variant<T, Error>;
} // namespace atri
