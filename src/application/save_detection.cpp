#include "application/save_internal.hpp"

#include <algorithm>
#include <fstream>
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
    for (auto& c : path)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c += 'a' - 'A';
        }
    }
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
    if (name.find("/save/") != std::string::npos || name.find("/saves/") != std::string::npos ||
        name.find("/savedata/") != std::string::npos || path.ends_with(".sav") || path.ends_with(".save") ||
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

Json Observe(const Scope& scope, const fs::path& file, const Json& before)
{
    const auto dir = scope.executable.parent_path();
    const auto profile = fs::canonical(file).parent_path();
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
                                  std::to_string(item->last_write_time().time_since_epoch().count()));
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
    return result;
}
} // namespace save

Result<Saves::Json> Saves::Observe(const std::string& installation, const Json& baseline) const
{
    return save::Apply(file_, Access::Read,
                       [&](Database& db)
                       {
                           return save::Observe(save::Load(db, file_, installation, false), file_, baseline);
                       });
}
} // namespace atri
