#pragma once

#include "core/result.hpp"

namespace atri
{
// Windows 优先读取当前用户的通用凭据，其他环境和未配置的目标使用指定的环境变量。
std::string ReadCredential(const std::string& target, const std::string& name, bool username = false,
                           bool* stored = nullptr);
#ifdef _WIN32
Result<bool> WriteCredential(const std::string& target, const std::string& username,
                             const std::string& value);
Result<bool> DeleteCredential(const std::string& target);
#endif
} // namespace atri
