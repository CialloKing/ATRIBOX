#pragma once

#include "core/export.hpp"

#include "application/library.hpp"

#include <map>

namespace atri
{
struct ScanOptions
{
    std::filesystem::path root;
    int depth = 1;
    std::vector<std::string> ignore;
    bool steam = false;
    bool all_steam_libraries = false;
    bool include_tools = false;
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
    // AppID 的作品建议可来自商店资料。只有已登记的本机安装实例拥有启动权限。
    std::vector<std::string> steam_games;
    std::vector<std::string> steam_installations;
    std::vector<std::string> suggested_titles;
    // 普通扫描按目录、Steam 扫描按 AppID 列出程序。待选时 executable 仅供预览。
    std::vector<std::string> programs;
    bool paired_engine = false;
    bool auxiliary = false;
    bool requires_selection = false;
    // 仅单作品文件夹导入区分根目录和子目录。普通扫描按各程序所在目录分组。
    bool nested = false;
    // 多选文件夹时保留识别边界，手选子目录程序也按原文件夹识别。
    std::filesystem::path game_folder;

    // 版本和目录线索只用于推荐搜索来源，不授予 Steam 启动权限。
    ATRIBOX_API bool SuggestsSteam() const;

    bool HiddenByDefault() const
    {
        return auxiliary || nested;
    }

    bool Registered() const
    {
        return !installation_id.empty() || !steam_installations.empty();
    }
};

struct ScanResult
{
    std::vector<Candidate> candidates;
    std::vector<std::string> steam_libraries;
    std::vector<std::string> skipped;
    std::map<std::string, std::string> skip_reasons;
};

ATRIBOX_API Result<ScanResult> Discover(const Library& library, const ScanOptions& options);
// 单作品导入只对预选或手选的程序做完整识别。首项 requires_selection 时用原目录和选中的路径再次调用。
ATRIBOX_API Result<ScanResult> DiscoverGame(const Library& library, const std::filesystem::path& root,
                                            const std::filesystem::path& program = {}, bool show_all = false);
// 每个输入视为一部作品，按输入顺序返回，重复程序只保留一次。
ATRIBOX_API Result<ScanResult> DiscoverGames(const Library& library,
                                             const std::vector<std::filesystem::path>& paths,
                                             bool show_all = false);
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
