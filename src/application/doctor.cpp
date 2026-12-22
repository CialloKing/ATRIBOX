#include "application/automation.hpp"
#include "application/save_internal.hpp"
#include "application/sync.hpp"
#include "platform/git.hpp"
#include "sync/repository.hpp"

#include <set>

#ifdef _WIN32
#include "platform/windows.hpp"
#else
#include <cerrno>
#include <unistd.h>
#endif

namespace atri::automation
{
namespace
{
namespace fs = std::filesystem;

Json& Problem(Json& report, const std::string& code, const std::string& object, const char* action,
              const char* impact, bool retryable = false)
{
    auto& item = report["issues"].emplace_back();
    item["code"] = code;
    item["object_id"] = object;
    item["suggestion"] = action;
    item["retryable"] = retryable;
    item["repair_preview"]["operation"] = action;
    item["repair_preview"]["impact"] = impact;
    return item;
}

std::error_code CheckFile(const fs::path& file, bool executable)
{
    std::error_code ec;
    if (!fs::is_regular_file(file, ec))
    {
        return ec ? ec : std::make_error_code(std::errc::no_such_file_or_directory);
    }
    // 文件属性可见不代表有权限读取或启动。仅请求打开句柄，不运行游戏。
#ifdef _WIN32
    const auto access = GENERIC_READ | (executable ? FILE_EXECUTE : 0);
    const auto raw = CreateFileW(file.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (raw == INVALID_HANDLE_VALUE)
    {
        const auto error = GetLastError();
        // Windows 的通用错误映射会把共享冲突也归为 permission_denied。
        if (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION)
        {
            return std::make_error_code(std::errc::device_or_resource_busy);
        }
        return std::error_code(error, std::system_category());
    }
    const auto handle = win::Own(raw);
#else
    if (::access(file.c_str(), R_OK | (executable ? X_OK : 0)) != 0)
    {
        return std::error_code(errno, std::generic_category());
    }
#endif
    return {};
}

void CheckInstallations(Database& db, Json& report, const std::string& game)
{
    auto installs =
        db.Prepare("SELECT i.id,i.executable,j.installation_id,e.game_id,e.id FROM installations i "
                   "JOIN editions e ON e.id=i.edition_id LEFT JOIN restore_journal j "
                   "ON j.installation_id=i.id JOIN accessible_games g ON g.id=e.game_id "
                   "WHERE g.deleted_at IS NULL AND (?1='' OR e.game_id=?1)");
    installs.Bind(1, game);
    std::size_t count = 0;
    while (installs.Step())
    {
        ++count;
        const auto issue = [&](const char* code, const char* action, const char* impact, bool retryable)
        {
            auto& item = Problem(report, code, installs.Text(0), action, impact, retryable);
            item["game_id"] = installs.Text(3);
            item["edition_id"] = installs.Text(4);
        };
        const auto ec = CheckFile(FromUtf8(installs.Text(1)), true);
        if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted)
        {
            issue("EXECUTABLE_ACCESS_DENIED", "check_permissions", "keep_installation", false);
        }
        else if (ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory)
        {
            issue("EXECUTABLE_NOT_FOUND", "game.relocate", "update_installation_path_only", true);
        }
        else if (ec)
        {
            issue("EXECUTABLE_UNAVAILABLE", "check_drive_or_lock", "keep_installation", true);
        }
        if (!installs.Text(2).empty())
        {
            issue("RESTORE_PENDING", "save.recover", "review_resume_or_rollback", false);
        }
    }
    report["installations_checked"] = count;
}
} // namespace

Json Diagnose(const Library& library, const std::string& game, bool full, const std::string& remote)
{
    const auto& file = library.File();
    storage::CheckLocalDatabase(file);
    Json report;
    report["database"] = "absent";
    report["schema_version"] = DatabaseSchemaId();
    report["read_only"] = true;
    report["full"] = full;
    report["issues"] = Json::array();
    report["dependencies"]["sqlite"] = sqlite3_libversion();
    report["dependencies"]["git"] = GitAvailable();
    const auto access = CheckFile(file, false);
    if (access == std::errc::no_such_file_or_directory)
    {
        Problem(report, "DATABASE_NOT_FOUND", "", "check_data_directory", "preserve_backups");
        return report;
    }
    std::optional<Database> opened;
    try
    {
        if (access == std::errc::permission_denied || access == std::errc::operation_not_permitted)
        {
            throw Error(5, "DATABASE_ACCESS_DENIED", "没有读取档案的权限");
        }
        if (access)
        {
            throw Error(9, "DATABASE_UNAVAILABLE", "无法访问档案，请检查磁盘或文件占用", true);
        }
        opened.emplace(storage::OpenLibrary(file, Access::Read));
        opened->Verify(full);
        auto identity =
            opened->Prepare("SELECT application_id,id FROM pragma_application_id,devices LIMIT 1");
        if (!identity.Step() || !sync::Identifier(identity.Text(1)))
        {
            throw Error(11, "INVALID_DATABASE", "档案设备标识无效");
        }
        report["application_id"] = identity.Number(0);
        report["device_id"] = identity.Text(1);
    }
    catch (const Error& error)
    {
        const bool damaged = error.code == "INVALID_DATABASE";
        const bool unsupported = error.code == "UNSUPPORTED_SCHEMA";
        const bool foreign = error.code == "FOREIGN_DATABASE";
        report["database"] = damaged       ? "damaged"
                             : unsupported ? "unsupported"
                             : foreign     ? "foreign"
                                           : "unavailable";
        Problem(report, error.code, "",
                damaged       ? "preserve_and_restore_backup"
                : unsupported ? "use_matching_version"
                : foreign     ? "check_data_directory"
                              : "check_database_access",
                damaged ? "restore_to_new_profile" : "preserve_original", error.retryable);
        report["exit_code"] = error.exit_code;
        report["message"] = error.message;
        return report;
    }
    report["database"] = "ok";
    auto& db = *opened;
    if (!report.at("dependencies").at("git") &&
        db.Prepare("SELECT 1 FROM remotes WHERE kind='git' LIMIT 1").Step())
    {
        Problem(report, "GIT_UNAVAILABLE", "", "check_git_path", "git_sync_only");
    }
    CheckInstallations(db, report, game);
    const save::Objects objects(file);
    std::set<std::string> verified;
    auto snaps = db.Prepare("SELECT s.id FROM snapshots s JOIN editions e ON e.id=s.edition_id "
                            "JOIN accessible_games g ON g.id=e.game_id "
                            "WHERE g.deleted_at IS NULL AND (?1='' OR e.game_id=?1)");
    snaps.Bind(1, game);
    while (snaps.Step())
    {
        try
        {
            const auto snap = save::Snapshot(db, snaps.Text(0));
            for (const auto& entry : snap.at("entries"))
            {
                const auto digest = entry.at("digest").get<std::string>();
                if (verified.contains(digest))
                {
                    continue;
                }
                if (full)
                {
                    objects.Verify(entry);
                }
                else
                {
                    const auto path = objects.Path(digest);
                    std::error_code ec;
                    if (!std::filesystem::is_regular_file(path, ec) ||
                        std::filesystem::file_size(path, ec) != entry.at("size") || ec)
                    {
                        throw Error(11, "DAMAGED_OBJECT", "存档对象缺失或大小不正确");
                    }
                }
                verified.insert(digest);
            }
        }
        catch (const Error& error)
        {
            Problem(report, error.code, snaps.Text(0), "sync.download", "add_to_timeline_only",
                    error.retryable);
        }
        catch (const Json::exception&)
        {
            Problem(report, "INVALID_DOCUMENT", snaps.Text(0), "sync.download", "add_to_timeline_only");
        }
    }
    report["objects_checked"] = verified.size();
    if (!remote.empty())
    {
        // 只在显式指定目标时检查外部服务，不触发同步或队列重试。
        const auto status = Sync(file).Inspect(remote);
        if (const auto* error = std::get_if<Error>(&status))
        {
            Problem(report, error->code, "", "sync.inspect", "inspect_target_only", error->retryable);
        }
        else
        {
            report["remote"] = std::get<Json>(status);
        }
    }
    return report;
}
} // namespace atri::automation
