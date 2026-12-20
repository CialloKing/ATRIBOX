#pragma once

#include <filesystem>
#include <string>

namespace atri
{
#ifdef _WIN32
std::string ReadRegistry(const std::filesystem::path& relative);
void CheckRegistry(const std::string& bytes);
void RestoreRegistry(const std::filesystem::path& relative, const std::string& before,
                     const std::string& after);
#endif
} // namespace atri
