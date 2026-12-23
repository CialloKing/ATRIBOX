#pragma once

#include "core/export.hpp"

#include "application/library.hpp"

namespace atri
{
struct ScanOptions
{
    std::filesystem::path root;
    int depth = 3;
    std::vector<std::string> ignore;
    bool steam = false;
    bool all_steam_libraries = false;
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
    // 整库扫描按目录列出全部程序。executable 仅用于预览，不代表用户已选择。
    std::vector<std::string> programs;
};

struct ScanResult
{
    std::vector<Candidate> candidates;
    std::vector<std::string> steam_libraries;
    std::vector<std::string> skipped;
};

ATRIBOX_API Result<ScanResult> Discover(const Library& library, const ScanOptions& options);
// 单作品导入只对唯一或已挑选的程序做完整识别。多候选时用原目录和选中的路径再次调用。
ATRIBOX_API Result<ScanResult> DiscoverGame(const Library& library, const std::filesystem::path& root,
                                            const std::filesystem::path& program = {});
#ifdef _WIN32
struct WatchedRoot
{
    std::string id;
    ScanOptions options;
    std::string state;
    std::vector<std::string> pending;
};
using WatchedRoots = std::vector<WatchedRoot>;
ATRIBOX_API Result<WatchedRoots> Watches(const Library& library);
ATRIBOX_API Result<std::string> Watch(const Library& library, const ScanOptions& options);
ATRIBOX_API Result<bool> Unwatch(const Library& library, const std::string& id);
#endif
} // namespace atri
