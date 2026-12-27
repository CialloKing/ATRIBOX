#pragma once

#include <cstdint>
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

struct Played
{
    std::string app;
    std::int64_t seconds;
};

std::optional<App> ReadApp(const std::filesystem::path& manifest);
std::vector<std::string> LibraryFolders(const std::filesystem::path& apps);
bool LocalFolder(const std::filesystem::path& path);
std::filesystem::path GameFolder(std::filesystem::path program);
void CheckInstalled(const std::filesystem::path& program, const std::string& id);
bool IsInstalledProgram(const std::filesystem::path& program);
std::optional<Played> ReadPlaytime(const std::filesystem::path& program, const std::string& id);
} // namespace atri::steam
