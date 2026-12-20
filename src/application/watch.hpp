#pragma once

#include "application/discovery.hpp"

#include <set>
#include <stop_token>

namespace atri
{
void WatchFolders(std::stop_token stop, const Library& library);
class Database;
void ObserveSaves(Database& db, const std::set<std::string>& installations);
void WatchSaves(std::stop_token stop, const std::filesystem::path& file);
} // namespace atri
