#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace atri::steam
{
struct App
{
    std::string id;
    std::string title;
    std::filesystem::path folder;
};

std::optional<App> ReadApp(const std::filesystem::path& manifest);
std::vector<std::string> LibraryFolders(const std::filesystem::path& apps);
bool LocalFolder(const std::filesystem::path& path);
std::filesystem::path GameFolder(std::filesystem::path program);
void CheckInstalled(const std::filesystem::path& program, const std::string& id);
} // namespace atri::steam
