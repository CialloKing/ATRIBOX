#pragma once

#include <filesystem>
#include <string>

namespace atri
{
inline std::filesystem::path FromUtf8(const std::string& text)
{
    return std::u8string(text.begin(), text.end());
}

inline std::string Utf8(const std::filesystem::path& path)
{
    const auto bytes = path.u8string();
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}
} // namespace atri
