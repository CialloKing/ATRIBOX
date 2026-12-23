#include "application/discovery.hpp"
#include "application/recognition.hpp"
#include "application/steam_manifest.hpp"
#include "application/store.hpp"
#include "core/content.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <set>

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

std::string Engine(const fs::path& path)
{
    const auto folder = path.parent_path();
    if (fs::exists(folder / "renpy"))
    {
        return "Ren'Py";
    }
    if (fs::exists(folder / "data.xp3"))
    {
        return "KiriKiri";
    }
    auto unityData = path.stem();
    unityData += "_Data";
    if (fs::exists(folder / "UnityPlayer.dll") || fs::exists(folder / unityData))
    {
        return "Unity";
    }
    if (fs::exists(folder / "www" / "js" / "rpg_core.js") || fs::exists(folder / "js" / "rmmz_core.js"))
    {
        return "RPG Maker";
    }
    return "";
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
        "unitycrash", "redist", "卸载", "更新", "设置", "补丁"
    };
    // clang-format on
    for (const auto prefix : prefixes)
    {
        if (name.starts_with(prefix))
        {
            return true;
        }
    }
    return false;
}

std::vector<Candidate> GroupPrograms(std::vector<Candidate> programs)
{
    std::map<std::string, std::size_t> folders;
    std::vector<Candidate> groups;
    for (auto& item : programs)
    {
        const auto key = item.steam_app_id.empty() ? storage::PathKey(FromUtf8(item.executable).parent_path())
                                                   : item.steam_app_id;
        const auto [it, added] = folders.try_emplace(key, groups.size());
        if (added)
        {
            groups.emplace_back();
        }
        auto& group = groups[it->second];
        group.programs.push_back(item.executable);
        // 程序已按评分排序。复扫时优先显示已登记的程序，避免备用启动器变成新作品。
        const auto priority = [](const Candidate& candidate)
        {
            if (candidate.installation_id.empty())
            {
                return 0;
            }
            return std::ranges::find(candidate.steam_installations, candidate.installation_id) !=
                           candidate.steam_installations.end()
                       ? 2
                       : 1;
        };
        if (added || priority(item) > priority(group))
        {
            item.programs = std::move(group.programs);
            group = std::move(item);
        }
    }
    return groups;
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

    ScanResult Run(bool single, const fs::path& program)
    {
        auto selected = fs::absolute(options_.root);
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
        if (single && fs::is_directory(root))
        {
            gameFolder_ = root;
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
                (!inside(program, root) && !inside(program, options_.root)))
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
        else if (fs::is_directory(root))
        {
            Walk(root, options_.depth, "", "");
            if (single && result_.candidates.size() == 1)
            {
                auto& item = result_.candidates.front();
                const auto path = FromUtf8(item.executable);
                Recognize(item, path, path);
            }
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
                              if (a.score != b.score)
                              {
                                  return a.score > b.score;
                              }
                              return a.executable != b.executable ? a.executable < b.executable
                                                                  : a.steam_app_id < b.steam_app_id;
                          });
        if (!single)
        {
            result_.candidates = GroupPrograms(std::move(result_.candidates));
        }
        return std::move(result_);
    }

  private:
    void Recognize(Candidate& item, const fs::path& path, const fs::path& selected)
    {
        auto titles = SuggestTitles(path, selected, gameFolder_);
        if (!titles.empty())
        {
            item.title = titles.front();
            if (!selected.empty())
            {
                item.suggested_titles = std::move(titles);
            }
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
        if (!gameFolder_.empty() && (auxiliary || installed_.contains(key)))
        {
            return;
        }
        auto& item = result_.candidates.emplace_back();
        item.executable = Utf8(path);
        item.title = title.empty() ? name : title;
        item.edition = app.empty() ? EditionName(FoldAscii(folder + " " + name)) : "Steam";
        if (item.edition == "默认版" && (fs::exists(path.parent_path() / "steam_api.dll") ||
                                         fs::exists(path.parent_path() / "steam_api64.dll")))
        {
            // DLL 仅提示发行版本，不推断启动授权或 App ID。
            item.edition = "Steam";
        }
        item.steam_app_id = app;
        item.engine = Engine(path);
        const bool similar = stem == FoldAscii(folder) || (!title.empty() && stem == FoldAscii(title));
        item.score = (auxiliary ? -100 : 0) + (similar ? 30 : 0) + (item.engine.empty() ? 0 : 20) +
                     (app.empty() ? 0 : 10);
        item.reason = auxiliary              ? "疑似维护工具"
                      : similar              ? "名称匹配"
                      : !item.engine.empty() ? "引擎特征"
                                             : "本机程序";
        if (installed_.contains(key))
        {
            item.installation_id = installed_.at(key);
        }
        // 先列出目录中的启动候选，确定具体程序后才读取版本资源和匹配作品。
        if (!gameFolder_.empty() && selected.empty())
        {
            return;
        }
        if (title.empty() && !auxiliary)
        {
            Recognize(item, path, item.installation_id.empty() ? selected : fs::path());
        }
        else
        {
            Match(item);
        }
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
    fs::path gameFolder_;
    std::map<std::string, std::string> installed_;
    std::map<std::string, std::vector<std::string>> titles_;
    std::map<std::string, std::set<std::string>> steamGames_;
    std::map<std::string, std::vector<std::string>> steamInstallations_;
    std::set<std::string> privatePaths_, privateApps_;
    std::set<std::pair<std::string, std::string>> seen_;
};

Result<ScanResult> Scan(const Library& library, const ScanOptions& options, bool single,
                        const fs::path& program)
{
    if (options.all_steam_libraries && !options.steam)
    {
        return Error(2, "INVALID_SCAN_ROOT", "扫描清单中的其他库需要启用 Steam 清单");
    }
    if (options.root.empty() || options.depth < 0 || options.depth > 32)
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
        return Scanner(options, std::get<Games>(games), library.File()).Run(single, program);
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

Result<ScanResult> Discover(const Library& library, const ScanOptions& options)
{
    return Scan(library, options, false, {});
}

Result<ScanResult> DiscoverGame(const Library& library, const fs::path& root, const fs::path& program)
{
    ScanOptions options;
    options.root = root;
    return Scan(library, options, true, program);
}
} // namespace atri
