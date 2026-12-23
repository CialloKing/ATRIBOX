#pragma once

#include <filesystem>
#include <string>

namespace atri
{
inline std::string FoldAscii(std::string text)
{
    for (auto& c : text)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c + 'a' - 'A');
        }
    }
    return text;
}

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
