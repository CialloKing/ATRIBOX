#include "application/automation.hpp"
#include "application/save_internal.hpp"
#include "application/sync_internal.hpp"
#include "core/formats.hpp"
#include "platform/git.hpp"
#include "sync/snapshots.hpp"

#include <map>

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
        db.Prepare("SELECT i.id,i.executable,j.installation_id,e.game_id,e.id FROM local_installations i "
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

void RemoteIssue(Json& report, const std::string& target, const std::string& code, bool retryable,
                 const std::string& scope = "remote", const std::string& edition = "",
                 const std::string& object = "")
{
    const bool auth = code == "REMOTE_AUTH_FAILED" || code == "AUTHENTICATION_FAILED" ||
                      code == "GIT_CREDENTIAL_REQUIRED" || code == "GIT_AUTH_FAILED" ||
                      code == "GIT_SSH_KEY_REJECTED" || code == "GIT_SSO_REQUIRED" ||
                      code == "PASSWORD_REQUIRED" || code == "CREDENTIAL_REQUIRED" ||
                      code == "KEY_FILE_FAILED";
    const bool tag = code.starts_with("TAG_");
    const bool content = code == "DAMAGED_OBJECT" || code == "MISSING_OBJECT";
    const bool proxy =
        code == "SYSTEM_PROXY_FAILED" || code.starts_with("GIT_PROXY_") || code.starts_with("REMOTE_PROXY_");
    const auto action = code.starts_with("GITHUB_")                             ? "check_gh_login"
                        : code == "GIT_WRITE_DENIED" || code == "GIT_FORBIDDEN" ? "check_repository_access"
                        : code == "GIT_REPOSITORY_NOT_FOUND"                    ? "check_repository_url"
                        : code.starts_with("GIT_TLS_")                          ? "check_tls"
                        : proxy                                                 ? "check_proxy"
                        : code.starts_with("GIT_SSH_HOST_")                     ? "verify_host_key"
                        : auth                                                  ? "check_credentials"
                        : tag                                                   ? "review_tag"
                        : content                                               ? "compare_backup"
                        : retryable                                             ? "check_connection"
                                                                                : "sync.inspect";
    const auto impact = tag ? "preserve_refs" : content ? "preserve_current_files" : "inspect_target_only";
    auto& issue = Problem(report, code, object, action, impact, retryable);
    if (const auto hint = sync::SyncHint(code); !hint.empty())
    {
        issue["message"] = hint;
    }
    issue["scope"] = scope;
    issue["remote_id"] = target;
    if (!edition.empty())
    {
        issue["edition_id"] = edition;
    }
}

void CheckRemote(Database& db, const fs::path& file, Json& report, const std::string& remote,
                 const std::string& expectedTarget, bool full, bool scoped)
{
    auto row = db.Prepare("SELECT id,kind FROM remotes WHERE name=?");
    row.Bind(1, remote);
    if (!row.Step() || !sync::Identifier(row.Text(0)))
    {
        RemoteIssue(report, "", "REMOTE_NOT_FOUND", false);
        return;
    }
    const auto id = row.Text(0);
    if (!expectedTarget.empty() && expectedTarget != id)
    {
        throw Error(5, "PERMISSION_DENIED", "同步目标已被替换");
    }
    SyncRequest request;
    request.remote = remote;
    request.expectedTarget = id;
    // 作品授权不覆盖目标中的其他版本，只检查目标身份，不展开或深读远端内容。
    const auto mode = scoped ? sync::Diagnosis::Identity
                      : full ? sync::Diagnosis::Full
                             : sync::Diagnosis::Quick;
    const auto status = sync::CheckTarget(file, request, mode);
    if (const auto* error = std::get_if<Error>(&status))
    {
        RemoteIssue(report, id, error->code, error->retryable);
        return;
    }
    const auto& result = std::get<Json>(status);
    auto& summary = report["remote"];
    summary["repository_id"] = result.at("repository_id");
    if (scoped)
    {
        return;
    }
    summary["remote_id"] = id;
    summary["kind"] = row.Text(1);
    summary["snapshots_checked"] = result.at("snapshots").size();
    for (const auto& item : result.at("anomalies"))
    {
        const auto reason = item.at("reason").get<std::string>();
        const auto code = reason == "missing"           ? "TAG_MISSING"
                          : reason == "mismatch"        ? "TAG_MISMATCH"
                          : reason == "orphan"          ? "TAG_ORPHAN"
                          : reason == "cleanup_pending" ? "TAG_CLEANUP_PENDING"
                                                        : reason;
        auto edition = item.value("edition_id", "");
        auto object = item.value("object_id", "");
        // 未纳入汇总的引用名不可信，禁止将任意文本、路径或凭据送回调用者。
        sync::ParseTag(item.value("ref", ""), edition, object);
        RemoteIssue(report, id, code, false, item.value("scope", "saves"), edition, object);
    }
}
} // namespace

Json Diagnose(const Library& library, const std::string& game, bool full, const std::string& remote,
              const std::string& expectedTarget)
{
    const auto& file = library.File();
    storage::CheckLocalDatabase(file);
    Json report;
    report["database"] = "absent";
    report["schema_version"] = database_schema_version;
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
        auto identity = opened->Prepare("SELECT application_id,id FROM pragma_application_id,current_device");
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
        Problem(report, "GIT_UNAVAILABLE", "", "check_git_path", "git_sync_only")["message"] =
            sync::SyncHint("GIT_UNAVAILABLE");
    }
    CheckInstallations(db, report, game);
    const save::Objects objects(file);
    std::map<std::string, std::uint64_t> verified;
    auto snaps =
        db.Prepare("SELECT s.id,e.id,e.game_id FROM snapshots s JOIN editions e ON e.id=s.edition_id "
                   "JOIN accessible_games g ON g.id=e.game_id "
                   "WHERE g.deleted_at IS NULL AND (?1='' OR e.game_id=?1)");
    snaps.Bind(1, game);
    while (snaps.Step())
    {
        const auto issue = [&](const std::string& code, bool retryable)
        {
            const auto action = code == "OBJECT_ACCESS_DENIED" ? "check_permissions"
                                : retryable                    ? "check_drive_or_lock"
                                                               : "compare_backup";
            auto& item = Problem(report, code, snaps.Text(0), action, "preserve_current_files", retryable);
            item["scope"] = "saves";
            item["edition_id"] = snaps.Text(1);
            item["game_id"] = snaps.Text(2);
        };
        try
        {
            const auto snap = save::Snapshot(db, snaps.Text(0));
            for (const auto& entry : snap.at("entries"))
            {
                const auto digest = entry.at("digest").get<std::string>();
                if (!entry.at("size").is_number_unsigned() || entry.size() != 2)
                {
                    throw Error(11, "INVALID_SNAPSHOT", "快照对象记录无效");
                }
                const auto size = entry.at("size").get<std::uint64_t>();
                if (verified.contains(digest))
                {
                    if (verified.at(digest) != size)
                    {
                        throw Error(11, "INVALID_SNAPSHOT", "同一存档对象的大小不一致");
                    }
                    continue;
                }
                const auto path = objects.Path(digest);
                auto ec = CheckFile(path, false);
                if (ec == std::errc::no_such_file_or_directory || ec == std::errc::not_a_directory)
                {
                    throw Error(11, "MISSING_OBJECT", "存档对象缺失");
                }
                if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted)
                {
                    throw Error(5, "OBJECT_ACCESS_DENIED", "没有读取存档对象的权限");
                }
                const auto actual = ec ? 0 : fs::file_size(path, ec);
                if (ec)
                {
                    throw Error(9, "OBJECT_UNAVAILABLE", "存档对象暂时不可用", true);
                }
                if (actual != size)
                {
                    throw Error(11, "DAMAGED_OBJECT", "存档对象大小不正确");
                }
                if (full)
                {
                    objects.Verify(entry);
                }
                verified.emplace(digest, size);
            }
        }
        catch (const Error& error)
        {
            issue(error.code, error.retryable);
        }
        catch (const Json::exception&)
        {
            issue("INVALID_DOCUMENT", false);
        }
    }
    report["objects_checked"] = verified.size();
    if (!remote.empty())
    {
        // 只在显式指定目标时检查外部服务，不触发同步或队列重试。
        CheckRemote(db, file, report, remote, expectedTarget, full, !game.empty());
    }
    return report;
}
} // namespace atri::automation
