#pragma once

#include "core/export.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace atri
{
struct Content
{
    std::string digest;
    std::uint64_t size = 0;
    bool operator==(const Content&) const = default;
};

std::string Digest(std::string_view bytes);
Content HashParts(std::size_t count, const std::function<std::string(std::size_t)>& read);
ATRIBOX_API Content HashFile(const std::filesystem::path& path,
                             const std::function<void(std::string_view)>& consume = nullptr);
bool ValidDigest(const std::string& digest);
bool Redirected(const std::filesystem::path& path);
ATRIBOX_API void CheckPath(const std::filesystem::path& path);
void PublishDirectory(const std::filesystem::path& stage, const std::filesystem::path& target);
void RequireComponent(const std::string& name);
std::filesystem::path Below(const std::filesystem::path& base, const std::string& relative);
} // namespace atri
