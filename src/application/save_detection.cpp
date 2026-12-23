#include "application/save_internal.hpp"
#include "application/sessions.hpp"

#ifdef _WIN32
#include "platform/file_monitor.hpp"
#endif

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace atri
{
namespace save
{
namespace
{
using storage::PathKey;
constexpr std::size_t sampleLimit = 4096;

bool HasSaveFolder(const std::string& path)
{
    return path.find("/save/") != std::string::npos || path.find("/saves/") != std::string::npos ||
           path.find("/savedata/") != std::string::npos || path.find("/save_data/") != std::string::npos ||
           path.find("/savegames/") != std::string::npos;
}

std::string Category(std::string path)
{
    path = FoldAscii(std::move(path));
    std::ranges::replace(path, '\\', '/');
    const auto name = "/" + path + "/";
    if (name.find("/cache/") != std::string::npos || name.find("/temp/") != std::string::npos ||
        path.ends_with(".tmp") || path.ends_with(".log"))
    {
        return "cache";
    }
    if (name.find("/screenshots/") != std::string::npos || name.find("/screenshot/") != std::string::npos ||
        path.ends_with(".png") || path.ends_with(".jpg") || path.ends_with(".jpeg"))
    {
        return "screenshot";
    }
    if (name.find("/config/") != std::string::npos || name.find("/settings/") != std::string::npos ||
        path.ends_with(".ini") || path.ends_with(".cfg") || path.ends_with("settings.json") ||
        path.ends_with("config.json"))
    {
        return "settings";
    }
    if (HasSaveFolder(name) || path.ends_with(".sav") || path.ends_with(".save") ||
        path.ends_with(".rpgsave") || path.ends_with(".rmmzsave"))
    {
        return "save";
    }
    return "unknown";
}

Json Candidate(const fs::path& location, const Json& root, const std::string& source,
               const std::string& engine, const std::string& category, const std::string& evidence)
{
    Json item;
    item["location"] = Utf8(location);
    item["root"] = root;
    item["source"] = source;
    item["engine"] = engine;
    item["category"] = category;
    item["evidence"] = evidence;
    item["confidence"] = source == "confirmed"                        ? "confirmed"
                         : (category == "save" && source != "common") ? "medium"
                                                                      : "low";
    return item;
}

Json Selector(const std::string& path, const std::string& kind)
{
    Json root;
    root["id"] = "save-" + Digest(kind + "\n" + path).substr(0, 12);
    root["base"] = kind == "registry" ? "hkcu" : "game";
    root["kind"] = kind;
    root["path"] = path;
    return root;
}

Json FileSelector(const fs::path& game, const fs::path& location, const std::string& kind)
{
    if (!Contains(game, location))
    {
        auto root = Selector(Utf8(location), kind);
        root["base"] = "absolute";
        return root;
    }
    // ETW 给出的大小写可能与安装路径不同，不能让相对路径含有 ".."。
    const auto relative = fs::path(location.native().substr(game.native().size())).relative_path();
    const auto bytes = relative.generic_u8string();
    return Selector(std::string(bytes.begin(), bytes.end()), kind);
}

#ifdef _WIN32
std::vector<fs::path> MonitorBases(const Scope& scope)
{
    std::vector<fs::path> folders;
    for (const std::string base : {"game", "documents", "saved_games", "roaming", "local", "steam_userdata"})
    {
        try
        {
            const auto path = BasePath(scope, base);
            folders.push_back(path);
            if (base == "local")
            {
                folders.push_back(path.parent_path() / "LocalLow");
            }
        }
        catch (const Error&)
        {
            // 非 Steam 安装或系统未提供该目录。
        }
    }
    return folders;
}
#endif

std::set<std::string> DirectoryBoundaries(const Scope& scope, const fs::path& profile,
                                          const Targets& programs, const std::vector<fs::path>& watched)
{
    // 不能从一次文件变化推断出对整个监听范围、游戏安装或活动档案的备份意图。
    std::set<std::string> boundaries;
    const auto protect = [&](fs::path path)
    {
        path.make_preferred();
        while (path.has_relative_path() && boundaries.insert(PathKey(path)).second)
        {
            path = path.parent_path();
        }
    };
    protect(profile);
    protect(scope.executable);
    for (const auto& program : programs)
    {
        protect(FromUtf8(program.executable));
    }
    for (const auto& root : scope.roots)
    {
        if (root.kind != "registry")
        {
            protect(root.location);
        }
    }
    for (const auto& folder : watched)
    {
        protect(folder);
    }
#ifdef _WIN32
    for (const auto& folder : MonitorBases(scope))
    {
        protect(folder);
    }
    std::error_code error;
    protect(fs::temp_directory_path(error));
#endif
    return boundaries;
}

Json DirectoryCandidates(const Scope& scope, const fs::path& profile, const Json& files,
                         const Targets& programs, const std::vector<fs::path>& watched = {})
{
    auto directories = Json::array();
    if (files.empty())
    {
        return directories;
    }
    const auto boundaries = DirectoryBoundaries(scope, profile, programs, watched);
    const auto game = scope.executable.parent_path();
    std::map<std::string, std::size_t> groups;
    for (const auto& file : files)
    {
        // 只从已核对的文件向上查找，不枚举旁边的文件。多槽位优先归到最近的专用存档目录。
        auto folder = FromUtf8(file.at("location").get<std::string>()).parent_path().make_preferred();
        if (!folder.has_relative_path() || boundaries.contains(PathKey(folder)) ||
            Utf8(folder.filename()).starts_with('.'))
        {
            continue;
        }
        for (auto parent = folder; parent.has_relative_path() && !boundaries.contains(PathKey(parent));
             parent = parent.parent_path())
        {
            if (HasSaveFolder("/" + FoldAscii(Utf8(parent.filename())) + "/"))
            {
                folder = parent;
                break;
            }
        }
        const auto [group, added] = groups.emplace(PathKey(folder), directories.size());
        if (added)
        {
            auto item = Candidate(folder, FileSelector(game, folder, "directory"), file.at("source"),
                                  file.at("engine"), Category(Utf8(folder.filename())), "contains_changes");
            // 写入证据只属于具体文件，不能据此声称整个目录都是游戏存档。
            item["confidence"] = "low";
            item["changed_files"] = 0;
            directories.push_back(std::move(item));
        }
        auto& item = directories.at(group->second);
        item["changed_files"] = item.at("changed_files").get<std::size_t>() + 1;
        if (item.at("category") == "unknown" && file.at("category") == "save")
        {
            item["category"] = "save";
        }
    }
    return directories;
}

fs::path Probe(const fs::path& dir, const std::string& relative)
{
    // 无法检查的候选不应阻止玩家编辑已经确认的规则。
    try
    {
        return Below(dir, relative);
    }
    catch (const Error&)
    {
        return fs::path();
    }
}

#ifdef _WIN32
Scope MonitorScope(Database& db, const fs::path& file, const std::string& installation, std::int64_t revision)
{
    auto scope = Load(db, file, installation, false);
    if (scope.gameRevision != revision)
    {
        throw Error(7, "OBSERVATION_CHANGED", "安装实例或作品已变化，请重新打开存档规则");
    }
    return scope;
}

bool PossibleSave(const fs::path& relative)
{
    // 在保存事件路径前过滤，以免浏览器缓存等无关变化占满 4096 项。
    const auto bytes = relative.generic_u8string();
    const auto name = FoldAscii(std::string(bytes.begin(), bytes.end()));
    const auto category = Category(name);
    if (category != "unknown")
    {
        return category == "save";
    }
    const auto file = FoldAscii(Utf8(relative.filename()));
    return file.ends_with(".dat") || file.ends_with(".bin") || file.ends_with(".ksd") ||
           file.ends_with(".asd") || file.ends_with(".lsd") || file.ends_with(".sl2") ||
           (file == "persistent" && name.starts_with("renpy/")) ||
           (file.ends_with(".json") && (file.find("save") != std::string::npos || file.starts_with("slot")));
}

Json MonitorCandidates(const Scope& scope, const fs::path& file, const win::FileActivity& activity,
                       const std::vector<fs::path>& folders)
{
    const bool exact = folders.empty();
    const auto profile = fs::canonical(file).parent_path();
    const auto dir = scope.executable.parent_path();
    std::set<std::string> seen{PathKey(scope.executable)};
    for (const auto& target : activity.targets)
    {
        seen.insert(PathKey(FromUtf8(target.executable)));
    }
    Json result;
    result["incomplete"] = activity.incomplete.load();
    auto& candidates = result["candidates"] = Json::array();
    for (const auto& path : activity.paths)
    {
        try
        {
            if (Contains(profile, path) || !seen.insert(PathKey(path)).second ||
                Utf8(path.filename()).starts_with('.') ||
                std::ranges::any_of(scope.roots,
                                    [&](const Root& root)
                                    {
                                        return root.kind != "registry" && Contains(root.location, path);
                                    }))
            {
                continue;
            }
            CheckPath(path);
            if (!fs::is_regular_file(path))
            {
                continue;
            }
            const auto root = FileSelector(dir, path, "file");
            const auto category = Category(root.at("path").get<std::string>());
            auto item = Candidate(path, root, exact ? "process" : "directory", "windows", category,
                                  exact ? "write_or_rename" : "changed_while_running");
            if (!exact)
            {
                item["confidence"] = "low";
            }
            candidates.push_back(std::move(item));
        }
        catch (const Error&)
        {
            // 已删除的临时文件、目录联接和不可访问路径不能变成规则。
        }
        catch (const fs::filesystem_error&)
        {
        }
    }
    std::stable_partition(candidates.begin(), candidates.end(),
                          [](const Json& item)
                          {
                              return item.at("category") == "save";
                          });
    result["directories"] = DirectoryCandidates(scope, profile, candidates, activity.targets, folders);
    return result;
}

void UnityRegistry(const Scope& scope, Json& result)
{
    const auto dir = scope.executable.parent_path();
    if (!fs::is_regular_file(Probe(dir, "UnityPlayer.dll")))
    {
        return;
    }
    const auto marker = Utf8(scope.executable.stem()) + "_Data/app.info";
    const auto info = Probe(dir, marker);
    if (!fs::is_regular_file(info) || fs::file_size(info) > 1024)
    {
        return;
    }
    std::ifstream input(info, std::ios::binary);
    std::string bytes(1024, '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(input.gcount()));
    std::istringstream lines(bytes);
    std::string vendor, title;
    if (!std::getline(lines, vendor) || !std::getline(lines, title))
    {
        return;
    }
    try
    {
        vendor = storage::RequireText(vendor);
        title = storage::RequireText(title);
        RequireComponent(vendor);
        RequireComponent(title);
        // 这里只从引擎元数据推测注册表位置。未选中并预览前不访问注册表或读取值。
        const auto path = "Software/" + vendor + "/" + title;
        const auto key = FromUtf8(path);
        if (Utf8(key) != path || std::ranges::any_of(scope.roots,
                                                     [&](const Root& root)
                                                     {
                                                         return root.kind == "registry" &&
                                                                PathKey(root.location) == PathKey(key);
                                                     }))
        {
            return;
        }
        result.push_back(Candidate(key, Selector(path, "registry"), "engine", "Unity", "registry", marker));
    }
    catch (const Error&)
    {
        // 无效的厂商名或产品名不能成为可选的注册表子树。
    }
}
#endif
} // namespace

Json Candidates(Database& db, const Scope& scope)
{
    auto candidates = Json::array();
    std::set<std::string> seen;
    for (const auto& root : scope.roots)
    {
        seen.insert(PathKey(root.location));
        auto category = root.kind == "registry" ? "registry" : Category(Utf8(root.location.filename()));
        candidates.push_back(Candidate(root.location, scope.definition.at("roots").at(candidates.size()),
                                       "confirmed", "user", category == "unknown" ? "save" : category,
                                       root.id));
    }
    auto catalog = db.Prepare(R"sql(
        SELECT engine,marker,candidate FROM rule_catalog
        UNION ALL SELECT 'local','',value FROM json_each(
            '["savedata","save","saves","cache","screenshots","config","settings"]')
    )sql");
    const auto dir = scope.executable.parent_path();
    const auto profile = fs::canonical(db.File()).parent_path();
    while (catalog.Step())
    {
        const auto marker = catalog.Text(1);
        const auto path = catalog.Text(2);
        if (!marker.empty() && !fs::exists(Probe(dir, marker)))
        {
            continue;
        }
        const auto location = Probe(dir, path);
        if (!fs::is_directory(location) || Contains(location, profile) || Contains(profile, location) ||
            !seen.insert(PathKey(location)).second)
        {
            continue;
        }
        candidates.push_back(Candidate(
            location, Selector(path, "directory"), marker.empty() ? "common" : "catalog", catalog.Text(0),
            marker.empty() ? Category(path) : "save", marker.empty() ? path : marker));
    }
#ifdef _WIN32
    UnityRegistry(scope, candidates);
#endif
    return candidates;
}

Json Observe(Database& db, const Scope& scope, const Json& before)
{
    const auto dir = scope.executable.parent_path();
    const auto profile = fs::canonical(db.File()).parent_path();
    CheckPath(dir);
    if (dir == dir.root_path() || Contains(profile, dir))
    {
        throw Error(11, "UNSAFE_SAVE_ROOT", "不能采样磁盘根目录或活动档案");
    }
    const auto programKey = PathKey(scope.executable);
    const auto profileKey = PathKey(profile);
    const auto key =
        Digest(scope.installation + "\n" + programKey + "\n" + std::to_string(scope.gameRevision));
    if (!before.is_null() &&
        (!before.is_object() || before.value("scope", "") != key || !before.contains("files") ||
         !before.at("files").is_object() || before.at("files").size() > sampleLimit))
    {
        throw Error(7, "OBSERVATION_CHANGED", "安装实例、目录或作品修订不符，请重新采样");
    }
    Json result;
    result["installation_id"] = scope.installation;
    result["revision"] = scope.gameRevision;
    auto& changes = result["candidates"] = Json::array();
    auto& sample = result["observation"];
    sample["scope"] = key;
    auto& files = sample["files"] = Json::object();
    std::size_t visited = 0;
    // 限制展开深度和数量，不跟随目录联接。基线仅参与比较，里面的字段绝不用于访问路径。
    for (fs::recursive_directory_iterator item(dir), end; item != end; ++item)
    {
        if (++visited > sampleLimit)
        {
            throw Error(11, "OBSERVATION_LIMIT", "目录超过 4096 项，请手工选择存档位置");
        }
        const auto& path = item->path();
        const auto pathKey = PathKey(path);
        if (Redirected(path) || pathKey == profileKey || Utf8(path.filename()).starts_with('.'))
        {
            item.disable_recursion_pending();
            continue;
        }
        if (item.depth() >= 2)
        {
            item.disable_recursion_pending();
        }
        if (!item->is_regular_file() || pathKey == programKey)
        {
            continue;
        }
        const auto bytes = path.lexically_relative(dir).generic_u8string();
        const std::string relative(bytes.begin(), bytes.end());
        const auto id = Digest(relative);
        const auto stamp = Digest(std::to_string(item->file_size()) + "/" +
                                  std::to_string(FileTimeTicks(item->last_write_time())));
        files[id] = stamp;
        if (!before.is_null())
        {
            const auto& previous = before.at("files");
            if ((!previous.contains(id) || previous.at(id) != stamp) && !Probe(dir, relative).empty())
            {
                changes.push_back(Candidate(path, Selector(relative, "file"), "observation", "local",
                                            Category(relative),
                                            previous.contains(id) ? "modified" : "created"));
            }
        }
    }
    result["directories"] =
        DirectoryCandidates(scope, profile, changes, storage::ReadPrograms(db, scope.installation));
    return result;
}
} // namespace save

#ifdef _WIN32
Result<Saves::Json> Saves::MonitorPlan(const std::string& installation, std::int64_t revision) const
{
    return save::Apply(file_, Access::Read,
                       [&](Database& db)
                       {
                           const auto scope = save::MonitorScope(db, file_, installation, revision);
                           Json plan;
                           auto& programs = plan["programs"] = Json::array();
                           for (const auto& target : storage::ReadPrograms(db, installation))
                           {
                               programs.push_back(target.executable);
                           }
                           auto& folders = plan["folders"] = Json::array();
                           for (const auto& folder : save::MonitorBases(scope))
                           {
                               try
                               {
                                   if (folder != folder.root_path() && !folder.native().starts_with(L"\\") &&
                                       GetDriveTypeW(folder.root_path().c_str()) != DRIVE_REMOTE)
                                   {
                                       CheckPath(folder);
                                       if (save::fs::is_directory(folder))
                                       {
                                           folders.push_back(Utf8(folder));
                                       }
                                   }
                               }
                               catch (const Error&)
                               {
                                   // 重定向或缺失的已知目录不阻止进程监控。
                               }
                           }
                           return plan;
                       });
}

namespace
{
Result<Saves::Json> RunMonitor(const std::filesystem::path& file, const std::string& installation,
                               std::int64_t revision, const std::vector<std::filesystem::path>& folders,
                               std::stop_token stop, const std::function<void()>& ready, HANDLE pipe)
{
    // 不在等待游戏期间持有数据库或事务。展示结果前再次校验可见性和修订。
    std::filesystem::path game;
    auto programs =
        storage::Invoke(file, Access::Read,
                        [&](Database& db)
                        {
                            game =
                                save::MonitorScope(db, file, installation, revision).executable.parent_path();
                            return storage::ReadPrograms(db, installation);
                        });
    if (const auto* error = std::get_if<Error>(&programs))
    {
        return *error;
    }
    win::FileActivity activity{std::get<Targets>(programs), stop, ready};
    try
    {
        if (folders.empty())
        {
            activity.control = pipe;
            activity.Attach();
            if (pipe)
            {
                win::ReceiveWrites(pipe, activity);
            }
            else
            {
                win::TraceWrites(activity);
            }
        }
        else
        {
            win::WatchChanges(activity, folders,
                              [&](const auto& folder, const auto& relative)
                              {
                                  try
                                  {
                                      return folder == game || save::PossibleSave(relative);
                                  }
                                  catch (const std::filesystem::filesystem_error&)
                                  {
                                      return false;
                                  }
                              });
        }
    }
    catch (const Error& error)
    {
        return error;
    }
    return save::Apply(file, Access::Read,
                       [&](Database& db)
                       {
                           auto scope = save::MonitorScope(db, file, installation, revision);
                           if (scope.revision)
                           {
                               save::Resolve(scope, file);
                           }
                           return save::MonitorCandidates(scope, file, activity, folders);
                       });
}
} // namespace

Result<Saves::ProcessMonitor> Saves::RequestMonitor(const std::string& installation, std::int64_t revision,
                                                    bool automatic) const
{
    const auto needed = storage::Invoke(file_, Access::Read,
                                        [&](Database& db)
                                        {
                                            const auto scope =
                                                save::MonitorScope(db, file_, installation, revision);
                                            return !automatic || !scope.revision;
                                        });
    if (const auto* error = std::get_if<Error>(&needed))
    {
        return *error;
    }
    if (!std::get<bool>(needed))
    {
        return ProcessMonitor();
    }
    try
    {
        auto pipe = std::shared_ptr<void>(win::RequestTrace());
        return ProcessMonitor(
            [file = file_, installation, revision, pipe](std::stop_token stop,
                                                         const std::function<void()>& ready)
            {
                return RunMonitor(file, installation, revision, {}, stop, ready, pipe.get());
            });
    }
    catch (const Error& error)
    {
        return error;
    }
}

Result<Saves::Json> Saves::Monitor(const std::string& installation, std::int64_t revision,
                                   const std::vector<std::filesystem::path>& folders, std::stop_token stop,
                                   const std::function<void()>& ready) const
{
    return RunMonitor(file_, installation, revision, folders, stop, ready, nullptr);
}
#endif

Result<Saves::Json> Saves::Observe(const std::string& installation, const Json& baseline) const
{
    return save::Apply(file_, Access::Read,
                       [&](Database& db)
                       {
                           return save::Observe(db, save::Load(db, file_, installation, false), baseline);
                       });
}
} // namespace atri
