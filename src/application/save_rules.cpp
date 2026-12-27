#include "application/save_internal.hpp"

#include <algorithm>
#include <cstdlib>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

#include <shlobj.h>
#endif

namespace atri
{
namespace save
{
namespace
{
[[noreturn]] void InvalidRule()
{
    throw Error(2, "INVALID_SAVE_RULE", "请检查存档根、相对路径、选择器和排除项");
}
} // namespace

fs::path BasePath(const Scope& scope, const std::string& name)
{
    if (name == "game")
    {
        return scope.executable.parent_path();
    }
    if (name == "steam_userdata")
    {
        auto parent = scope.executable.parent_path();
        while (!scope.steam.empty() && parent != parent.root_path())
        {
            if (storage::PathKey(parent.filename()) == "steamapps")
            {
                return parent.parent_path() / "userdata";
            }
            parent = parent.parent_path();
        }
        throw Error(3, "STEAM_USERDATA_UNKNOWN", "无法从安装位置确定 Steam 用户目录，请手动指定");
    }
#ifdef _WIN32
    const KNOWNFOLDERID* id = nullptr;
    if (name == "profile")
    {
        id = &FOLDERID_Profile;
    }
    else if (name == "documents")
    {
        id = &FOLDERID_Documents;
    }
    else if (name == "roaming")
    {
        id = &FOLDERID_RoamingAppData;
    }
    else if (name == "local")
    {
        id = &FOLDERID_LocalAppData;
    }
    else if (name == "saved_games")
    {
        id = &FOLDERID_SavedGames;
    }
    if (id)
    {
        PWSTR raw = nullptr;
        const auto result = SHGetKnownFolderPath(*id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(raw, CoTaskMemFree);
        if (FAILED(result))
        {
            throw Error(9, "SAVE_BASE_UNAVAILABLE", "无法确定系统存档目录");
        }
        return fs::path(raw);
    }
#else
    if (const auto* home = std::getenv("HOME"))
    {
        if (name == "profile")
        {
            return home;
        }
        if (name == "documents")
        {
            return fs::path(home) / "Documents";
        }
    }
#endif
    throw Error(2, "SAVE_BASE_UNAVAILABLE", "当前系统无法解析此存档根变量");
}

namespace
{
void MakePortable(const Scope& scope, Json& item, std::size_t index)
{
    // 本机允许手工指定绝对位置。只输出能在另一台设备重新解析的变量和相对选择器。
    if (item.at("base") == "absolute")
    {
        const auto& location = scope.roots.at(index).location;
        // clang-format off
        static constexpr const char* variables[] =
        {
            "game", "steam_userdata", "saved_games", "documents", "roaming", "local", "profile"
        };
        // clang-format on
        for (const auto* variable : variables)
        {
            fs::path folder;
            try
            {
                folder = BasePath(scope, variable);
            }
            catch (const Error& error)
            {
                if (error.code == "SAVE_BASE_UNAVAILABLE" || error.code == "STEAM_USERDATA_UNKNOWN")
                {
                    continue;
                }
                throw;
            }
            const auto relative = location.lexically_relative(folder);
            if (relative.empty() || relative == "." || *relative.begin() == "..")
            {
                continue;
            }
            const auto bytes = relative.generic_u8string();
            item["base"] = variable;
            item["path"] = std::string(bytes.begin(), bytes.end());
            break;
        }
    }
    const auto absolute = [](const std::string& mask)
    {
        return mask.starts_with('/') || mask.starts_with('\\') || mask.find(':') != std::string::npos;
    };
    if (item.at("base") == "absolute" || std::ranges::any_of(scope.roots.at(index).exclude, absolute))
    {
        throw Error(2, "NON_PORTABLE_RULE",
                    "roots[" + std::to_string(index) + "] 含无法交换的本机路径，请改用根变量和相对路径");
    }
}

} // namespace

bool Contains(const fs::path& parent, fs::path child)
{
    const auto key = storage::PathKey(fs::path(parent).make_preferred());
    child.make_preferred();
    for (;;)
    {
        if (key == storage::PathKey(child))
        {
            return true;
        }
        if (child == child.parent_path() || child.parent_path().empty())
        {
            return false;
        }
        child = child.parent_path();
    }
}

namespace
{
void ReadCompatibility(Database& db, Scope& scope)
{
    scope.compatible.clear();
    if (!scope.definition.contains("compatible_editions"))
    {
        return;
    }
    const auto& ids = scope.definition.at("compatible_editions");
    if (!ids.is_array() || ids.size() > 64)
    {
        InvalidRule();
    }
    auto match = db.Prepare("SELECT 1 FROM editions WHERE game_id=?1 AND id=?2");
    match.Bind(1, scope.game);
    for (const auto& value : ids)
    {
        if (!value.is_string())
        {
            InvalidRule();
        }
        const auto id = value.get<std::string>();
        match.Bind(2, id);
        if (id == scope.edition || !match.Step() ||
            std::ranges::find(scope.compatible, id) != scope.compatible.end())
        {
            throw Error(7, "INCOMPATIBLE_EDITION", "兼容版本必须是同一作品下不重复的其他版本");
        }
        scope.compatible.push_back(id);
        match.Reset();
    }
}

} // namespace

void Resolve(Scope& scope, const fs::path& file)
{
    auto& rules = scope.definition;
    if (rules.at("schema_version") != 1)
    {
        throw Error(11, "UNSUPPORTED_RULE_SCHEMA", "不支持该存档规则的 schema_version");
    }
    if (!rules.at("roots").is_array() || rules.at("roots").empty() || rules.at("roots").size() > 64)
    {
        InvalidRule();
    }
    // 导入只接受数据选择器，不保存来源附带的动作或命令。
    for (const auto& [key, value] : rules.items())
    {
        if (key != "schema_version" && key != "roots" && key != "auto_exit" && key != "interval_minutes" &&
            key != "on_change" && key != "keep" && key != "hotkey" && key != "compatible_editions")
        {
            InvalidRule();
        }
    }
    if ((rules.contains("keep") && !rules.at("keep").is_number_integer()) ||
        (rules.contains("interval_minutes") && !rules.at("interval_minutes").is_number_integer()))
    {
        InvalidRule();
    }
    const auto keep = rules.value("keep", std::int64_t(30));
    const auto interval = rules.value("interval_minutes", std::int64_t(0));
    rules["auto_exit"] = rules.value("auto_exit", true);
    rules["on_change"] = rules.value("on_change", false);
    rules["hotkey"] = rules.value("hotkey", false);
    if (keep < 1 || keep > 10000 || interval < 0 || interval > 1440)
    {
        InvalidRule();
    }
    rules["keep"] = keep;
    rules["interval_minutes"] = interval;
    const auto profile = fs::canonical(file).parent_path();
    scope.roots.clear();
    const auto append = [&](const Json& item)
    {
        Root root;
        root.id = item.at("id").get<std::string>();
        RequireComponent(root.id);
        const auto base = item.at("base").get<std::string>();
        const auto path = item.at("path").get<std::string>();
        root.kind = item.value("kind", "directory");
        root.exclude = item.value("exclude", std::vector<std::string>());
        if (root.id.size() > 96 || root.id.front() == '.' ||
            item.size() != 3 + item.count("kind") + item.count("exclude"))
        {
            InvalidRule();
        }
        for (const auto& pattern : root.exclude)
        {
            if (pattern.empty() || pattern.find('\0') != std::string::npos || pattern.size() > 256)
            {
                InvalidRule();
            }
        }
        if (base == "hkcu" && root.kind == "registry")
        {
#ifdef _WIN32
            // 注册表只允许显式指定当前用户下的产品子树，禁止把路径当作脚本导入。
            if (!path.starts_with("Software/") || std::ranges::count(path, '/') < 2 || !root.exclude.empty())
            {
                InvalidRule();
            }
            for (const auto& part : FromUtf8(path))
            {
                RequireComponent(Utf8(part));
            }
            if (path.find('\\') != std::string::npos || path.find("//") != std::string::npos)
            {
                InvalidRule();
            }
            root.location = FromUtf8(path);
#else
            throw Error(2, "UNSUPPORTED_REGISTRY", "当前系统不支持 Windows 注册表");
#endif
        }
        else
        {
            if (root.kind != "directory" && root.kind != "file")
            {
                InvalidRule();
            }
            if (base == "absolute")
            {
                root.location = FromUtf8(path);
                CheckPath(root.location);
            }
            else
            {
                root.location = Below(BasePath(scope, base), path);
            }
            if (root.location == root.location.root_path() || Contains(root.location, profile) ||
                Contains(profile, root.location) || Contains(root.location, scope.executable) ||
                (fs::exists(root.location) && (root.kind == "file" ? !fs::is_regular_file(root.location)
                                                                   : !fs::is_directory(root.location))))
            {
                throw Error(11, "UNSAFE_SAVE_ROOT",
                            "请选择独立的存档位置，不能覆盖游戏程序、磁盘根或活动档案");
            }
        }
        for (const auto& other : scope.roots)
        {
            if (storage::PathKey(FromUtf8(root.id)) == storage::PathKey(FromUtf8(other.id)) ||
                Contains(other.location, root.location) || Contains(root.location, other.location))
            {
                throw Error(7, "DUPLICATE_SAVE_ROOT", "存档根 ID 重复或位置相互包含");
            }
        }
        scope.roots.push_back(std::move(root));
    };
    for (const auto& item : rules.at("roots"))
    {
        try
        {
            append(item);
        }
        catch (const Error& error)
        {
            throw Error(error.exit_code, error.code,
                        "roots[" + std::to_string(scope.roots.size()) + "] " + error.message,
                        error.retryable);
        }
        catch (const Json::exception&)
        {
            throw Error(2, "INVALID_SAVE_RULE",
                        "roots[" + std::to_string(scope.roots.size()) + "] 缺少字段或字段类型无效");
        }
    }
}

Scope Load(Database& db, const fs::path& file, const std::string& installation, bool required)
{
    auto row = db.Prepare(R"sql(
        SELECT e.game_id,e.id,i.executable,g.revision,s.app_id,r.revision,r.definition,g.status
          FROM local_installations i JOIN editions e ON e.id=i.edition_id JOIN accessible_games g ON g.id=e.game_id
          LEFT JOIN steam_apps s ON s.installation_id=i.id
          LEFT JOIN save_rules r ON r.installation_id=i.id
         WHERE i.id=? AND g.deleted_at IS NULL
    )sql");
    row.Bind(1, installation);
    if (!row.Step())
    {
        throw Error(3, "INSTALLATION_NOT_FOUND", "找不到存档规则对应的安装实例");
    }
    Scope scope;
    scope.game = row.Text(0);
    scope.edition = row.Text(1);
    scope.installation = installation;
    scope.executable = FromUtf8(row.Text(2));
    scope.gameRevision = row.Number(3);
    scope.steam = row.Text(4);
    scope.revision = row.Number(5);
    scope.gameStatus = row.Text(7);
    if (scope.revision)
    {
        scope.definition = Json::parse(row.Text(6));
        ReadCompatibility(db, scope);
        if (required)
        {
            Resolve(scope, file);
        }
    }
    else if (required)
    {
        throw Error(3, "RULE_NOT_FOUND", "请先预览并确认存档规则");
    }
    return scope;
}

Json Describe(const Scope& scope)
{
    Json result;
    result["game_id"] = scope.game;
    result["edition_id"] = scope.edition;
    result["installation_id"] = scope.installation;
    result["revision"] = scope.gameRevision;
    result["rule_revision"] = scope.revision;
    result["steam_backup_only"] = !scope.steam.empty();
    result["rules"] = scope.definition;
    auto& resolved = result["resolved"] = Json::array();
    for (const auto& root : scope.roots)
    {
        Json item;
        item["id"] = root.id;
        item["kind"] = root.kind;
        item["location"] = Utf8(root.location);
        resolved.push_back(std::move(item));
    }
    return result;
}
} // namespace save

Saves::Saves(std::filesystem::path database) : file_(std::move(database))
{
}

Result<Saves::Json> Saves::Rules(const std::string& installation, bool detect) const
{
    return save::Apply(
        file_, Access::Read,
        [&](Database& db)
        {
            auto scope = save::Load(db, file_, installation, false);
            if (scope.revision)
            {
                save::Resolve(scope, file_);
            }
            auto result = save::Describe(scope);
            auto journal = db.Prepare("SELECT installation_id FROM restore_journal WHERE edition_id=?");
            journal.Bind(1, scope.edition);
            result["recovery_installation"] = journal.Step() ? journal.Text(0) : "";
            auto status = db.Prepare("SELECT activity,last_result FROM save_rules WHERE installation_id=?");
            status.Bind(1, installation);
            if (status.Step())
            {
                result["activity"] = status.Text(0);
                result["last_result"] = status.Text(1);
            }
            if (detect)
            {
                result["candidates"] = save::Candidates(db, scope);
                auto& editions = result["other_editions"] = Json::array();
                const auto game = storage::Find(db, scope.game, scope.gameRevision);
                for (const auto& edition : game.editions)
                {
                    if (edition.id != scope.edition)
                    {
                        auto& other = editions.emplace_back();
                        other["id"] = edition.id;
                        other["name"] = edition.name;
                    }
                }
            }
            return result;
        });
}

Result<Saves::Json> Saves::ExportRules(const std::string& installation) const
{
    return save::Apply(file_, Access::Read,
                       [&](Database& db)
                       {
                           auto scope = save::Load(db, file_, installation);
                           // 本机版本 ID 和授权不能随可移植的文件选择器传到另一份档案。
                           scope.definition.erase("compatible_editions");
                           auto& roots = scope.definition.at("roots");
                           for (std::size_t i = 0; i < roots.size(); ++i)
                           {
                               save::MakePortable(scope, roots.at(i), i);
                           }
                           return scope.definition;
                       });
}

Result<Saves::Json> Saves::PreviewBackup(const std::string& installation) const
{
    return save::Apply(file_, Access::Read,
                       [&](Database& db)
                       {
                           return save::Selection(save::Objects(file_), save::Load(db, file_, installation));
                       });
}

Result<Saves::Json> Saves::Configure(const std::string& installation, const Json& rules,
                                     std::int64_t gameRevision, bool preview, bool confirmed,
                                     bool listFiles) const
{
    if (!preview && !confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先确认存档范围");
    }
    return save::Apply(
        file_, preview ? Access::Read : Access::Write,
        [&](Database& db)
        {
            auto scope = save::Load(db, file_, installation, false);
            if (scope.gameRevision != gameRevision)
            {
                throw Error(7, "REVISION_CONFLICT", "作品已变化，请重新预览存档范围");
            }
            const auto old = scope.definition;
            scope.definition = rules;
            save::ReadCompatibility(db, scope);
            save::Resolve(scope, file_);
            if (!preview && old != scope.definition)
            {
                save::ScopeLock lock(file_, scope.edition);
                Transaction tx(db);
                storage::Find(db, scope.game, gameRevision);
                save::Guard(db, scope.edition);
                auto update =
                    db.Prepare("INSERT INTO save_rules(installation_id,revision,definition) VALUES(?,1,?) "
                               "ON CONFLICT(installation_id) DO UPDATE SET "
                               "revision=revision+1,definition=excluded.definition,"
                               "activity='idle',event=event+1,last_result=''");
                update.Bind(1, installation);
                update.Bind(2, scope.definition.dump());
                update.Step();
                storage::Touch(db, scope.game);
                tx.Commit();
                ++scope.gameRevision;
                ++scope.revision;
            }
            auto result = save::Describe(scope);
            result["dry_run"] = preview;
            if (preview)
            {
                result["expire_after_next"] = save::ExpiringSnapshots(db, scope, "");
                if (listFiles)
                {
                    result["selection"] = save::Selection(save::Objects(file_), scope);
                }
            }
            return result;
        });
}
} // namespace atri
