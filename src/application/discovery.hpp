#pragma once

#include "application/library.hpp"

namespace atri
{
struct ScanOptions
{
    std::filesystem::path root;
    int depth = 3;
    std::vector<std::string> ignore;
    bool steam = false;
};

struct Candidate
{
    std::string executable;
    std::string title;
    std::string edition;
    std::string steam_app_id;
    std::string engine;
    std::string reason;
    int score = 0;
    std::string installation_id;
    std::vector<std::string> matching_games;
    std::vector<std::string> suggested_titles;
};

struct ScanResult
{
    std::vector<Candidate> candidates;
    std::vector<std::string> steam_libraries;
    std::vector<std::string> skipped;
};

Result<ScanResult> Discover(const Library& library, const ScanOptions& options);
#ifdef _WIN32
struct WatchedRoot
{
    std::string id;
    ScanOptions options;
    std::string state;
    std::vector<std::string> pending;
};
using WatchedRoots = std::vector<WatchedRoot>;
Result<WatchedRoots> Watches(const Library& library);
Result<std::string> Watch(const Library& library, const ScanOptions& options);
Result<bool> Unwatch(const Library& library, const std::string& id);
#endif
} // namespace atri
