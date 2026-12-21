#pragma once

#include <string>

namespace atri
{
// Windows 优先读取当前用户的通用凭据，其他环境和未配置的目标使用指定的环境变量。
std::string ReadCredential(const std::string& target, const std::string& name, bool username = false);
} // namespace atri
