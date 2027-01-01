#include "application/discovery.hpp"
#include "application/recognition.hpp"
#include "application/steam_manifest.hpp"
#include "application/store.hpp"
#include "core/content.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <set>
#include <span>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

#include <shobjidl.h>
#include <wrl/client.h>
#endif

namespace atri
{
namespace
{
namespace fs = std::filesystem;

fs::path Shortcut(const fs::path& file)
{
#ifdef _WIN32
    struct Apartment
    {
        HRESULT status = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        ~Apartment()
        {
            if (SUCCEEDED(status))
            {
                CoUninitialize();
            }
        }
    } apartment;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> saved;
    std::wstring name(32768, L'\0');
    // 不调用 Resolve，不执行快捷方式的参数、脚本或自定义工作目录。
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
        SUCCEEDED(link.As(&saved)) && SUCCEEDED(saved->Load(file.c_str(), STGM_READ)) &&
        link->GetPath(name.data(), static_cast<int>(name.size()), nullptr, SLGP_RAWPATH) == S_OK)
    {
        const fs::path target(name.c_str());
        if (target.is_absolute() && !target.native().starts_with(L"\\") &&
            GetDriveTypeW(target.root_path().c_str()) != DRIVE_REMOTE)
        {
            return target;
        }
    }
#else
    (void)file;
#endif
    throw Error(11, "INVALID_SHORTCUT", "无法读取指向本地程序的 Windows 快捷方式");
}

struct EngineMatch
{
    std::string name;
    bool paired = false;
};

bool MarkerFile(const fs::path& entry)
{
    return fs::is_regular_file(fs::symlink_status(entry)) && !Redirected(entry);
}

EngineMatch Engine(const fs::path& path, const std::string& stem)
{
    const auto folder = path.parent_path();
    const auto dir = [](const fs::path& entry)
    {
        return fs::is_directory(fs::symlink_status(entry)) && !Redirected(entry);
    };
    // 同名数据目录和 Game.exe 的配套文件能区分同目录程序，共用运行库只能提示引擎。
    auto unityData = path.stem();
    unityData += "_Data";
    if (dir(folder / unityData))
    {
        return EngineMatch("Unity", true);
    }
    if (stem == "game" && (MarkerFile(folder / "Game.ini") || dir(folder / "www")))
    {
        return EngineMatch("RPG Maker", true);
    }
    if (dir(folder / "renpy") && dir(folder / "game"))
    {
        return EngineMatch("Ren'Py");
    }
    if (MarkerFile(folder / "data.xp3"))
    {
        return EngineMatch("KiriKiri");
    }
    if (MarkerFile(folder / "UnityPlayer.dll"))
    {
        return EngineMatch("Unity");
    }
    if ((dir(folder / "www") && dir(folder / "www/js") && MarkerFile(folder / "www/js/rpg_core.js")) ||
        (dir(folder / "js") && MarkerFile(folder / "js/rmmz_core.js")))
    {
        return EngineMatch("RPG Maker");
    }
    return EngineMatch();
}

std::string EditionName(const std::string& title)
{
    if (title.find("汉化") != std::string::npos || title.find("中文") != std::string::npos)
    {
        return "汉化版";
    }
    if (title.find("体験") != std::string::npos || title.find("体验") != std::string::npos ||
        title.ends_with("demo"))
    {
        return "体验版";
    }
    if (title.find("初回") != std::string::npos)
    {
        return "初回版";
    }
    if (title.find("补丁") != std::string::npos || title.ends_with("patch"))
    {
        return "补丁版";
    }
    return "默认版";
}

bool Auxiliary(const std::string& name)
{
    // clang-format off
    static constexpr std::string_view prefixes[] =
    {
        "unins", "setup", "install", "update", "patch", "config", "setting", "crash",
        "unitycrash", "redist", "vc_redist", "vcredist", "dxsetup", "卸载", "更新", "设置", "补丁"
    };
    // clang-format on
    for (const auto prefix : prefixes)
    {
        if (name.starts_with(prefix))
        {
            return true;
        }
    }
    return name.ends_with("游戏设置") || name.ends_with("汉化补丁") || name.ends_with("设置工具");
}

bool Alternative(std::string_view name)
{
    // 这些入口可能承载语言、转区、位数或不同剧情，不能仅凭原版的同名数据目录跳过选择。
    // clang-format off
    static constexpr std::string_view markers[] =
    {
        "launcher", "启动", "起動", "汉化", "漢化", "中文", "简体", "繁体", "原版", "chs", "cht",
        "chinese", "original", "简中", "繁中", "簡中",
        "locale", "leproc", "lrproc", "ntlea", "转区", "轉區", "x86", "x64", "win32", "win64",
        "32bit", "64bit", "chapter", "episode", "章节", "第", "fandisc", "fd"
    };
    // clang-format on
    return name == "start" || name == "launch" || name == "play" || name == "le" || name == "cn" ||
           name == "jp" || name.ends_with("_le") || name.ends_with("_cn") || name.ends_with("32") ||
           name.ends_with("64") ||
           std::ranges::any_of(markers,
                               [&](auto marker)
                               {
                                   return name.find(marker) != std::string_view::npos;
                               });
}

int ChinesePreference(const fs::path& path)
{
    const auto stem = FoldAscii(Utf8(path.stem()));
    if (stem.find("chs") != std::string::npos)
    {
        return 2;
    }
    if (stem.find("原版") != std::string::npos || stem.find("转区") != std::string::npos ||
        stem.find("轉區") != std::string::npos)
    {
        return 0;
    }
    return HasChineseName(stem) ? 1 : 0;
}

bool ClearLead(std::span<const Candidate> programs)
{
    const auto& first = programs.front();
    constexpr int minimumLead = 30;
    if (first.score - programs[1].score < minimumLead)
    {
        return false;
    }
    const auto path = FromUtf8(first.executable);
    const auto name = FoldAscii(Utf8(path.stem()));
    if (Alternative(name))
    {
        return false;
    }
    for (std::size_t i = 1; i < programs.size(); ++i)
    {
        const auto& item = programs[i];
        const auto other = FromUtf8(item.executable);
        const auto stem = FoldAscii(Utf8(other.stem()));
        if (other.parent_path() != path.parent_path() || item.paired_engine || Alternative(stem) ||
            stem.starts_with(name) || name.starts_with(stem))
        {
            return false;
        }
    }
    return true;
}

bool Preselect(std::span<Candidate> programs)
{
    if (programs.size() < 2)
    {
        return !programs.empty();
    }
    // 原版往往独占同名数据目录。先找唯一的中文入口，同级有多个时保留手选。
    int preference = 0;
    auto preferred = programs.end();
    for (auto it = programs.begin(); it != programs.end(); ++it)
    {
        const int rank = ChinesePreference(FromUtf8(it->executable));
        if (rank > preference)
        {
            preference = rank;
            preferred = it;
        }
        else if (rank == preference)
        {
            preferred = programs.end();
        }
    }
    if (preference > 0)
    {
        if (preferred == programs.end())
        {
            return false;
        }
        preferred->reason = preference == 2 ? "文件名包含 CHS" : "中文文件名";
        std::rotate(programs.begin(), preferred, preferred + 1);
        return true;
    }
    return ClearLead(programs);
}

class Scanner
{
  public:
    Scanner(const ScanOptions& options, const Games& games, const fs::path& file) : options_(options)
    {
        if (fs::exists(file))
        {
            auto db = storage::OpenLibrary(file, Access::Read);
            auto paths =
                db.Prepare("SELECT path_key FROM local_installations WHERE id IN private_ids UNION ALL "
                           "SELECT path_key FROM local_programs WHERE installation_id IN private_ids");
            while (paths.Step())
            {
                privatePaths_.insert(paths.Text(0));
            }
            // 只有完成启动交接的本机安装实例才会记住方案。它只用于已登记路径之间的排序。
            auto launched = db.Prepare("SELECT id FROM local_installations WHERE last_preset<>''");
            while (launched.Step())
            {
                launched_.insert(launched.Text(0));
            }
            if (options_.steam)
            {
                auto hidden = db.Prepare("SELECT app_id FROM steam_apps WHERE installation_id IN private_ids "
                                         "AND installation_id IN (SELECT id FROM local_installations) "
                                         "UNION ALL SELECT external_id FROM external_ids "
                                         "WHERE source='steam' AND game_id IN private_ids");
                while (hidden.Step())
                {
                    privateApps_.insert(hidden.Text(0));
                }
                auto stores = db.Prepare("SELECT external_id,game_id FROM external_ids "
                                         "JOIN accessible_games ON game_id=id "
                                         "WHERE source='steam' AND deleted_at IS NULL");
                while (stores.Step())
                {
                    steamGames_[stores.Text(0)].insert(stores.Text(1));
                }
            }
        }
        for (const auto& game : games)
        {
            titles_[FoldAscii(game.title)].push_back(game.id);
            for (const auto& edition : game.editions)
            {
                for (const auto& installed : edition.installations)
                {
                    installed_[storage::PathKey(FromUtf8(installed.executable))] = installed.id;
                    if (options_.steam && !installed.steam_app_id.empty())
                    {
                        steamGames_[installed.steam_app_id].insert(game.id);
                        steamInstallations_[installed.steam_app_id].push_back(installed.id);
                    }
                }
            }
        }
    }

    ScanResult Run(const fs::path& input, bool single, const fs::path& program)
    {
        auto selected = fs::absolute(input);
        if (options_.steam)
        {
            selected = selected.lexically_normal();
            if (!selected.has_filename() && selected.has_relative_path())
            {
                selected = selected.parent_path();
            }
            if (!steam::LocalFolder(selected))
            {
                throw Error(3, "STEAM_LIBRARY_NOT_FOUND", "请选择本机 Steam 库目录");
            }
        }
        const auto root = fs::canonical(selected);
        const bool directory = fs::is_directory(root);
        if (single && directory)
        {
            gameFolder_ = root;
        }
        else if (directory && !options_.steam)
        {
            scanRoot_ = root;
        }
        if (!program.empty())
        {
            const auto inside = [](const fs::path& file, const fs::path& folder)
            {
                const auto relative = file.lexically_relative(folder);
                return !relative.empty() && *relative.begin() != "..";
            };
            // 先限定在原目录或扫描返回的规范目录内，避免探测无关路径。
            if (gameFolder_.empty() || FoldAscii(Utf8(program.extension())) != ".exe" ||
                (!inside(program, root) && !inside(program, input)))
            {
                throw Error(2, "INVALID_SCAN_ROOT", "请选择目录内的启动程序");
            }
            // 先拒绝候选展示期间新增的重解析点，再统一 Windows 短路径和大小写。
            CheckPath(program);
            const auto path = fs::canonical(program);
            if (!inside(path, root) || !fs::is_regular_file(path))
            {
                throw Error(9, "SCAN_FAILED", "无法读取选中的启动程序");
            }
            Inspect(path, "", "", path);
        }
        else if (options_.steam)
        {
            Steam(FoldAscii(Utf8(root.filename())) == "steamapps" ? root : root / "steamapps");
        }
        else if (directory)
        {
            Walk(root, options_.depth, "", "");
        }
        else
        {
            const auto path = FoldAscii(Utf8(root.extension())) == ".lnk" ? Shortcut(root) : root;
            if (FoldAscii(Utf8(path.extension())) != ".exe" || !fs::is_regular_file(path))
            {
                throw Error(2, "INVALID_SCAN_ROOT", "请选择目录、可执行程序或快捷方式");
            }
            Inspect(fs::canonical(path), "", "", root);
        }
        std::ranges::sort(result_.candidates,
                          [](const Candidate& a, const Candidate& b)
                          {
                              if (a.HiddenByDefault() != b.HiddenByDefault())
                              {
                                  return !a.HiddenByDefault();
                              }
                              if (a.score != b.score)
                              {
                                  return a.score > b.score;
                              }
                              return a.executable != b.executable ? a.executable < b.executable
                                                                  : a.steam_app_id < b.steam_app_id;
                          });
        if (!directory || !program.empty())
        {
            // 直接指定程序或快捷方式是明确选择，允许覆盖维护工具判断。
            if (!single && !result_.candidates.empty())
            {
                auto& item = result_.candidates.front();
                item.programs.push_back(item.executable);
            }
        }
        else if (single || result_.candidates.empty())
        {
            auto* item = SelectProgram(result_.candidates, root);
            if (item && !item->requires_selection)
            {
                const auto path = FromUtf8(item->executable);
                Recognize(*item, path, path);
            }
        }
        else
        {
            GroupPrograms();
        }
        return std::move(result_);
    }

    ScanResult GamesFromPaths(const std::vector<fs::path>& paths)
    {
        ScanResult batch;
        std::set<std::string> programs;
        for (const auto& path : paths)
        {
            // 共享库索引，目录遍历和候选排序彼此独立。单个快捷方式失效不能中断整批。
            result_ = ScanResult();
            seen_.clear();
            gameFolder_.clear();
            ScanResult found;
            try
            {
                found = Run(path, true, {});
            }
            catch (const Error&)
            {
                batch.skipped.push_back(Utf8(path));
                continue;
            }
            catch (const fs::filesystem_error&)
            {
                batch.skipped.push_back(Utf8(path));
                continue;
            }
            if (found.candidates.empty())
            {
                batch.skipped.push_back(Utf8(path));
                batch.skip_reasons.merge(found.skip_reasons);
                continue;
            }
            auto& item = found.candidates.front();
            const auto key = item.requires_selection ? gameFolder_ : FromUtf8(item.executable);
            if (!programs.insert(storage::PathKey(key)).second)
            {
                batch.skipped.push_back(Utf8(path));
                continue;
            }
            item.game_folder = gameFolder_;
            for (const auto& choice : found.candidates)
            {
                item.programs.push_back(choice.executable);
            }
            batch.candidates.push_back(std::move(item));
        }
        return batch;
    }

  private:
    Candidate* SelectProgram(std::vector<Candidate>& programs, const fs::path& folder)
    {
        if (programs.empty() && std::ranges::find(result_.skipped, Utf8(folder)) != result_.skipped.end())
        {
            // 根目录读取失败时保留原有诊断，避免把访问错误误报成没有可用程序。
            return nullptr;
        }
        if (!options_.include_tools)
        {
            std::erase_if(programs,
                          [](const Candidate& item)
                          {
                              return item.HiddenByDefault() && item.installation_id.empty();
                          });
        }
        if (programs.empty())
        {
            const auto path = Utf8(folder);
            if (result_.skip_reasons.try_emplace(path, "no_valid_program").second)
            {
                result_.skipped.push_back(path);
            }
            return nullptr;
        }
        // 复扫保留已登记路径，不按文件名改写用户的选择。
        const auto best = std::ranges::max_element(programs, {},
                                                   [this](const Candidate& item)
                                                   {
                                                       return Priority(item);
                                                   });
        if (best->Registered())
        {
            return &*best;
        }
        // 展开全部只增加可手选的路径，不改变预选结果。没有可见程序时等待用户选择。
        const auto hidden = std::ranges::find_if(programs, &Candidate::HiddenByDefault);
        programs.front().requires_selection = !Preselect({programs.begin(), hidden});
        return &programs.front();
    }

    int Priority(const Candidate& item) const
    {
        if (item.installation_id.empty())
        {
            return 0;
        }
        const bool sameApp = std::ranges::find(item.steam_installations, item.installation_id) !=
                             item.steam_installations.end();
        return 1 + 2 * sameApp + launched_.contains(item.installation_id);
    }

    void GroupPrograms()
    {
        std::map<std::string, std::size_t> folders;
        std::vector<std::vector<Candidate>> groups;
        for (auto& item : result_.candidates)
        {
            const auto key = item.steam_app_id.empty()
                                 ? storage::PathKey(FromUtf8(item.executable).parent_path())
                                 : item.steam_app_id;
            const auto [it, added] = folders.try_emplace(key, groups.size());
            if (added)
            {
                groups.emplace_back();
            }
            groups[it->second].push_back(std::move(item));
        }
        result_.candidates.clear();
        for (auto& group : groups)
        {
            const auto folder = FromUtf8(group.front().executable).parent_path();
            if (auto* best = SelectProgram(group, folder))
            {
                best->programs.reserve(group.size());
                for (const auto& item : group)
                {
                    best->programs.push_back(item.executable);
                }
                result_.candidates.push_back(std::move(*best));
            }
        }
    }

    void Recognize(Candidate& item, const fs::path& path, const fs::path& selected)
    {
        auto titles = RecognizeTitles(path, selected, gameFolder_, {}, scanRoot_);
        if (!titles.local.empty() || !scanRoot_.empty())
        {
            item.title = std::move(titles.local);
        }
        if (!selected.empty())
        {
            item.suggested_titles = std::move(titles.search);
        }
        if (!gameFolder_.empty() && item.edition == "默认版")
        {
            item.edition = EditionName(FoldAscii(Utf8(gameFolder_.filename())));
        }
        Match(item);
    }

    void Match(Candidate& item)
    {
        if (!item.steam_app_id.empty())
        {
            const auto& games = steamGames_[item.steam_app_id];
            item.steam_games.assign(games.begin(), games.end());
            item.steam_installations = steamInstallations_[item.steam_app_id];
        }
        if (const auto found = titles_.find(FoldAscii(item.title)); found != titles_.end())
        {
            item.matching_games = found->second;
        }
    }

    void Inspect(const fs::path& path, const std::string& title, const std::string& app,
                 const fs::path& selected = {})
    {
        const auto key = storage::PathKey(path);
        if (privatePaths_.contains(key) || !seen_.emplace(app, key).second)
        {
            return;
        }
        const auto name = Utf8(path.stem());
        const auto folder = Utf8(path.parent_path().filename());
        const auto stem = FoldAscii(name);
        const bool auxiliary = Auxiliary(stem);
        if (!gameFolder_.empty() && installed_.contains(key))
        {
            return;
        }
        // Walk 会跳过读取失败的文件。检查完整后再加入候选，防止半成品被当作唯一程序预选。
        Candidate item;
        item.executable = Utf8(path);
        item.title = title.empty() ? name : title;
        item.auxiliary = auxiliary;
        item.nested = !gameFolder_.empty() && path.parent_path() != gameFolder_;
        item.edition = app.empty() ? EditionName(FoldAscii(folder + " " + name)) : "Steam";
        if (item.edition == "默认版" && (MarkerFile(path.parent_path() / "steam_api.dll") ||
                                         MarkerFile(path.parent_path() / "steam_api64.dll")))
        {
            // DLL 仅提示发行版本，不推断启动授权或 App ID。
            item.edition = "Steam";
        }
        item.steam_app_id = app;
        const auto engine = auxiliary ? EngineMatch() : Engine(path, stem);
        item.engine = engine.name;
        item.paired_engine = engine.paired;
        const bool similar = stem == FoldAscii(folder) || (!title.empty() && stem == FoldAscii(title));
        item.score = (auxiliary ? -100 : 0) + (similar ? 30 : 0) + (item.engine.empty() ? 0 : 20) +
                     (engine.paired ? 30 : 0) + (app.empty() ? 0 : 10);
        item.reason = auxiliary              ? "疑似维护工具"
                      : engine.paired        ? "程序与引擎结构匹配"
                      : similar              ? "名称匹配"
                      : !item.engine.empty() ? "引擎特征"
                                             : "本机程序";
        if (installed_.contains(key))
        {
            item.installation_id = installed_.at(key);
        }
        // 先列出目录中的启动候选，确定具体程序后才读取版本资源和匹配作品。
        if (gameFolder_.empty() || !selected.empty())
        {
            if (title.empty() && !auxiliary)
            {
                Recognize(item, path, item.installation_id.empty() ? selected : fs::path());
            }
            else
            {
                Match(item);
            }
        }
        result_.candidates.push_back(std::move(item));
    }

    void Walk(const fs::path& folder, int remaining, const std::string& title, const std::string& app)
    {
        std::error_code error;
        fs::directory_iterator it(folder, error);
        for (; !error && it != fs::directory_iterator(); it.increment(error))
        {
            const auto path = it->path();
            const auto name = FoldAscii(Utf8(path.filename()));
            if (std::ranges::any_of(options_.ignore,
                                    [&](const std::string& skip)
                                    {
                                        return name == FoldAscii(skip);
                                    }))
            {
                continue;
            }
            try
            {
                if (Redirected(path))
                {
                    result_.skipped.push_back(Utf8(path));
                }
                else if (remaining > 0 && it->is_directory())
                {
                    Walk(path, remaining - 1, title, app);
                }
                else if (name.ends_with(".exe") && it->is_regular_file())
                {
                    Inspect(path, title, app);
                }
            }
            catch (const fs::filesystem_error&)
            {
                result_.skipped.push_back(Utf8(path));
            }
            catch (const Error&)
            {
                result_.skipped.push_back(Utf8(path));
            }
        }
        if (error)
        {
            result_.skipped.push_back(Utf8(folder));
        }
    }

    // 分库或单份清单不可用时保留其他候选。
    template <class Read> void TrySteam(const std::string& item, Read read)
    {
        try
        {
            if (read())
            {
                return;
            }
        }
        catch (const fs::filesystem_error&)
        {
        }
        catch (const Error&)
        {
        }
        result_.skipped.push_back(item);
    }

    void ScanApps(const fs::path& apps)
    {
        std::error_code error;
        fs::directory_iterator it(apps, error);
        for (; !error && it != fs::directory_iterator(); it.increment(error))
        {
            const auto file = it->path();
            const auto name = FoldAscii(Utf8(file.filename()));
            if (!name.starts_with("appmanifest_") || !name.ends_with(".acf"))
            {
                continue;
            }
            TrySteam(Utf8(file),
                     [&]
                     {
                         const auto app = steam::ReadApp(file);
                         if (app && !privateApps_.contains(app->id))
                         {
                             const auto title =
                                 app->title.empty() ? Utf8(app->folder.filename()) : app->title;
                             Walk(app->folder, options_.depth, title, app->id);
                         }
                         return app.has_value();
                     });
        }
        if (error)
        {
            result_.skipped.push_back(Utf8(apps));
        }
    }

    void Steam(const fs::path& apps)
    {
        if (!steam::LocalFolder(apps))
        {
            throw Error(3, "STEAM_LIBRARY_NOT_FOUND", "请选择包含 steamapps 的本机目录或 steamapps 本身");
        }
        ScanApps(apps);
        TrySteam(Utf8(apps / "libraryfolders.vdf"),
                 [&]
                 {
                     result_.steam_libraries = steam::LibraryFolders(apps);
                     return true;
                 });
        if (!options_.all_steam_libraries)
        {
            return;
        }
        std::set<std::string> scanned;
        scanned.insert(storage::PathKey(apps));
        for (const auto& name : result_.steam_libraries)
        {
            TrySteam(name,
                     [&]
                     {
                         const auto extra = FromUtf8(name) / "steamapps";
                         if (!steam::LocalFolder(extra))
                         {
                             return false;
                         }
                         const auto folder = fs::canonical(extra);
                         if (scanned.insert(storage::PathKey(folder)).second)
                         {
                             ScanApps(folder);
                         }
                         return true;
                     });
        }
    }

    const ScanOptions& options_;
    ScanResult result_;
    fs::path gameFolder_, scanRoot_;
    std::map<std::string, std::string> installed_;
    std::map<std::string, std::vector<std::string>> titles_;
    std::map<std::string, std::set<std::string>> steamGames_;
    std::map<std::string, std::vector<std::string>> steamInstallations_;
    std::set<std::string> privatePaths_, privateApps_, launched_;
    std::set<std::pair<std::string, std::string>> seen_;
};

Result<ScanResult> Scan(const Library& library, const ScanOptions& options, bool single,
                        const fs::path& program, const std::vector<fs::path>& paths = {})
{
    if (options.all_steam_libraries && !options.steam)
    {
        return Error(2, "INVALID_SCAN_ROOT", "扫描清单中的其他库需要启用 Steam 清单");
    }
    if ((options.root.empty() && paths.empty()) || options.depth < 0 || options.depth > 32)
    {
        return Error(2, "INVALID_SCAN_ROOT", "必须指定扫描位置，深度为 0 到 32");
    }
    auto games = library.List();
    if (const auto* error = std::get_if<Error>(&games))
    {
        return *error;
    }
    try
    {
        Scanner scanner(options, std::get<Games>(games), library.File());
        return paths.empty() ? scanner.Run(options.root, single, program) : scanner.GamesFromPaths(paths);
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const std::filesystem::filesystem_error&)
    {
        return Error(9, "SCAN_FAILED", "无法访问指定位置，请检查目录、磁盘和读取权限");
    }
}
} // namespace

bool Candidate::SuggestsSteam() const
{
    return !steam_app_id.empty() || edition == "Steam" || !steam::GameFolder(FromUtf8(executable)).empty();
}

Result<ScanResult> Discover(const Library& library, const ScanOptions& options)
{
    return Scan(library, options, false, {});
}

Result<ScanResult> DiscoverGame(const Library& library, const fs::path& root, const fs::path& program,
                                bool show_all)
{
    ScanOptions options;
    options.root = root;
    // 单部作品的“显示全部程序”仍可查看更深的子目录。
    options.depth = 3;
    options.include_tools = show_all;
    return Scan(library, options, true, program);
}

Result<ScanResult> DiscoverGames(const Library& library, const std::vector<fs::path>& paths, bool show_all)
{
    ScanOptions options;
    options.depth = 3;
    options.include_tools = show_all;
    return Scan(library, options, true, {}, paths);
}
} // namespace atri
