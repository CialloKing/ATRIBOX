#include "application/save_evidence.hpp"
#include "application/save_internal.hpp"
#include "application/sessions.hpp"

#ifdef _WIN32
#include "application/steam_manifest.hpp"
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

std::string Category(std::string path)
{
    path = FoldAscii(std::move(path));
    std::ranges::replace(path, '\\', '/');
    const auto name = "/" + path + "/";
    if (name.find("/cache/") != std::string::npos || name.find("/temp/") != std::string::npos ||
        name.find("/logs/") != std::string::npos || path.ends_with(".tmp") || path.ends_with(".log") ||
        path.ends_with(".cache"))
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
    if (SaveExtension(path) || (path.find('/') == path.npos && FolderHint(path) == Hint::Save))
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

struct SaveGroup
{
    Json directory;
    std::size_t changes = 0;
    std::vector<Json*> matches;
    bool strong = false;
};

void RateGroup(SaveGroup& group)
{
    auto& directory = group.directory;
    directory["changed_files"] = group.changes;
    directory["confidence"] = "low";
    const auto count = group.matches.size();
    if (!count)
    {
        return;
    }
    directory["matched_save_files"] = count;
    // 外部公共目录可能同时有其他游戏存档，文件名再相似也不能归给当前作品。
    if (directory.at("source") == "directory" && directory.at("root").at("base") != "game")
    {
        return;
    }
    // 进程写入专用目录本身就是强证据。只有时间关联时，不能用普通数据文件堆出高置信度。
    const bool high =
        directory.at("source") == "process" ? group.strong || count >= 2 : group.strong && count >= 3;
    const auto confidence = high ? "high" : "medium";
    directory["confidence"] = confidence;
    for (auto* file : group.matches)
    {
        (*file)["matched_save_files"] = count;
        (*file)["confidence"] = confidence;
    }
}

Json RankChanges(const Scope& scope, const fs::path& profile, Json& files, const Targets& programs,
                 const std::vector<fs::path>& watched = {})
{
    auto directories = Json::array();
    if (files.empty())
    {
        return directories;
    }
    const auto boundaries = DirectoryBoundaries(scope, profile, programs, watched);
    const auto game = scope.executable.parent_path();
    std::map<std::string, SaveGroup> groups;
    for (auto& file : files)
    {
        // 只从已核对的文件向上查找，不枚举旁边的文件。多槽位优先归到最近的专用存档目录。
        const auto path = FromUtf8(file.at("location").get<std::string>());
        auto folder = path.parent_path().make_preferred();
        if (!folder.has_relative_path() || boundaries.contains(PathKey(folder)) ||
            Utf8(folder.filename()).starts_with('.'))
        {
            continue;
        }
        auto hint = Hint::None;
        for (auto parent = folder; parent.has_relative_path() && !boundaries.contains(PathKey(parent));
             parent = parent.parent_path())
        {
            const auto evidence = FolderHint(FoldAscii(Utf8(parent.filename())));
            if (evidence == Hint::Save)
            {
                folder = parent;
                hint = evidence;
                break;
            }
            if (evidence == Hint::Data)
            {
                // 通用数据目录只作线索，不扩大至可能包含整套游戏资源的上级目录。
                hint = evidence;
            }
        }
        auto& group = groups[PathKey(folder)];
        auto& item = group.directory;
        if (item.is_null())
        {
            item = Candidate(folder, FileSelector(game, folder, "directory"), file.at("source"),
                             file.at("engine"), Category(Utf8(folder.filename())), "contains_changes");
        }
        ++group.changes;
        if (file.at("category") != "unknown" && file.at("category") != "save")
        {
            continue;
        }
        const auto evidence = FileHint(hint, FoldAscii(Utf8(path.filename())));
        if (evidence != Hint::None)
        {
            item["category"] = "save";
            file["category"] = "save";
            group.strong |= evidence == Hint::Save;
            group.matches.push_back(&file);
        }
    }
    for (auto& [key, group] : groups)
    {
        RateGroup(group);
        directories.push_back(std::move(group.directory));
    }
    // 所有分组用完文件引用后再排序，保持同一档位内的原有顺序。
    const auto rank = [](const Json& item)
    {
        const auto& confidence = item.at("confidence");
        return confidence == "high" ? 0 : confidence == "medium" ? 1 : item.at("category") == "save" ? 2 : 3;
    };
    for (auto* items : {&directories, &files})
    {
        std::stable_sort(items->begin(), items->end(),
                         [&](const Json& a, const Json& b)
                         {
                             return rank(a) < rank(b);
                         });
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

struct ObservationKeys
{
    std::string current;
    std::string beforeLaunch;

    bool Accepts(const std::string& key) const
    {
        return !key.empty() && (key == current || key == beforeLaunch);
    }
};

ObservationKeys Identify(const Scope& scope, const Targets& programs)
{
    auto identity = Json::array({scope.game, scope.edition, scope.installation, PathKey(scope.executable),
                                 scope.steam, scope.revision});
    for (const auto& target : programs)
    {
        identity.push_back(PathKey(FromUtf8(target.executable)));
    }
    const auto key = [&](std::int64_t revision, bool canStart)
    {
        return Digest(Json::array({identity, revision, canStart}).dump());
    };
    // 首次启动会将未游玩（含旧状态）改为游玩中，作品修订恰好增加一次。
    // 只接受这个方向的变化，安装、计时程序和规则必须仍然相同。
    ObservationKeys keys;
    keys.current = key(scope.gameRevision, scope.gameStatus != "playing" && scope.gameStatus != "completed");
    if (scope.gameStatus == "playing")
    {
        keys.beforeLaunch = key(scope.gameRevision - 1, true);
    }
    return keys;
}

#ifdef _WIN32
struct MonitorSetup
{
    Scope scope;
    Targets programs;
    std::string key;
};

MonitorSetup MonitorScope(Database& db, const fs::path& file, const std::string& installation,
                          std::int64_t revision, const std::string& previous = {})
{
    auto scope = Load(db, file, installation, false);
    auto programs = storage::ReadPrograms(db, installation);
    auto keys = Identify(scope, programs);
    if (previous.empty() ? scope.gameRevision != revision : !keys.Accepts(previous))
    {
        throw Error(7, "OBSERVATION_CHANGED", "安装实例或作品已变化，请重新打开存档规则");
    }
    return {std::move(scope), std::move(programs), std::move(keys.current)};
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
    auto hint = Hint::None;
    for (const auto& part : relative.parent_path())
    {
        hint = std::max(hint, FolderHint(FoldAscii(Utf8(part))));
    }
    return file.ends_with(".dat") || file.ends_with(".bin") || FileHint(hint, file) != Hint::None;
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
                Utf8(path.filename()).starts_with('.'))
            {
                continue;
            }
            CheckPath(path);
            if (!fs::is_regular_file(path))
            {
                continue;
            }
            const auto root = FileSelector(dir, path, "file");
            auto relative = root.at("path").get<std::string>();
            if (root.at("base") == "absolute")
            {
                // 监听根之外的 Temp、Settings 等父目录不属于本次文件变化。
                for (const auto& folder : folders)
                {
                    if (Contains(folder, path))
                    {
                        relative = Utf8(path.lexically_relative(folder));
                        break;
                    }
                }
            }
            const auto category = Category(relative);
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
    result["directories"] = RankChanges(scope, profile, candidates, activity.targets, folders);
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
    const auto programs = storage::ReadPrograms(db, scope.installation);
    const auto keys = Identify(scope, programs);
    if (!before.is_null() &&
        (!before.is_object() || !keys.Accepts(before.value("scope", "")) || !before.contains("files") ||
         !before.at("files").is_object() || before.at("files").size() > sampleLimit))
    {
        throw Error(7, "OBSERVATION_CHANGED", "安装实例、目录或作品修订不符，请重新采样");
    }
    Json result;
    result["installation_id"] = scope.installation;
    result["revision"] = scope.gameRevision;
    auto& changes = result["candidates"] = Json::array();
    auto& sample = result["observation"];
    sample["scope"] = keys.current;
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
        const auto name = FoldAscii(Utf8(path.filename()));
        if (Redirected(path) || pathKey == profileKey || name.starts_with('.') ||
            (item->is_directory() && GraphicsCache(name)))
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
    result["directories"] = RankChanges(scope, profile, changes, programs);
    return result;
}
} // namespace save

#ifdef _WIN32
Result<Saves::Json> Saves::MonitorPlan(const std::string& installation, std::int64_t revision) const
{
    return save::Apply(file_, Access::Read,
                       [&](Database& db)
                       {
                           const auto setup = save::MonitorScope(db, file_, installation, revision);
                           Json plan;
                           auto& programs = plan["programs"] = Json::array();
                           for (const auto& target : setup.programs)
                           {
                               programs.push_back(target.executable);
                           }
                           auto& folders = plan["folders"] = Json::array();
                           for (const auto& folder : save::MonitorBases(setup.scope))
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
                               std::stop_token stop, const std::function<void()>& ready, HANDLE pipe,
                               const std::string& previous = {})
{
    // 不在等待游戏期间持有数据库或事务。展示结果前再次校验可见性和修订。
    const auto request =
        storage::Invoke(file, Access::Read,
                        [&](Database& db)
                        {
                            return save::MonitorScope(db, file, installation, revision, previous);
                        });
    if (const auto* error = std::get_if<Error>(&request))
    {
        return *error;
    }
    const auto& setup = std::get<save::MonitorSetup>(request);
    const auto game = setup.scope.executable.parent_path();
    win::FileActivity activity{setup.programs, stop, ready};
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
                           // 旧范围也可能选错。手动监控应按本次写入重新列出候选，保存时再校验重叠。
                           const auto current =
                               save::MonitorScope(db, file, installation, revision, setup.key);
                           auto report = save::MonitorCandidates(current.scope, file, activity, folders);
                           report["revision"] = current.scope.gameRevision;
                           return report;
                       });
}
} // namespace

Result<Saves::ProcessMonitor> Saves::RequestMonitor(const std::string& installation, std::int64_t revision,
                                                    bool automatic) const
{
    const auto request = storage::Invoke(file_, Access::Read,
                                         [&](Database& db)
                                         {
                                             const auto setup =
                                                 save::MonitorScope(db, file_, installation, revision);
                                             const auto& scope = setup.scope;
                                             // 手选程序要核对清单，商店资料不能证明安装来源。
                                             if (automatic && (scope.revision || !scope.steam.empty() ||
                                                               steam::IsInstalledProgram(scope.executable)))
                                             {
                                                 return std::string();
                                             }
                                             return setup.key;
                                         });
    if (const auto* error = std::get_if<Error>(&request))
    {
        return *error;
    }
    const auto& key = std::get<std::string>(request);
    if (key.empty())
    {
        return ProcessMonitor();
    }
    try
    {
        auto pipe = std::shared_ptr<void>(win::RequestTrace());
        return ProcessMonitor(
            [file = file_, installation, revision, pipe, key](std::stop_token stop,
                                                              const std::function<void()>& ready)
            {
                return RunMonitor(file, installation, revision, {}, stop, ready, pipe.get(), key);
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
