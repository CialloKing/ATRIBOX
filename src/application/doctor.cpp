#include "application/automation.hpp"
#include "application/save_internal.hpp"
#include "application/sync.hpp"

#include <set>

namespace atri::automation
{
Json Diagnose(const Library& library, const std::string& game, bool full, const std::string& remote)
{
    const auto& file = library.File();
    storage::CheckLocalDatabase(file);
    Json report;
    report["database"] = "absent";
    report["schema_version"] = schema_version;
    report["read_only"] = true;
    report["full"] = full;
    auto& issues = report["issues"] = Json::array();
    if (!std::filesystem::exists(file))
    {
        return report;
    }
    auto issue = [&](const std::string& code, const std::string& object, const std::string& action,
                     bool retryable = false)
    {
        Json item;
        item["code"] = code;
        item["object_id"] = object;
        item["suggestion"] = action;
        item["retryable"] = retryable;
        issues.push_back(std::move(item));
    };
    auto db = storage::OpenLibrary(file, Access::Read);
    auto check = db.Prepare(full ? "PRAGMA integrity_check" : "PRAGMA quick_check");
    if (!check.Step() || check.Text(0) != "ok" || db.Prepare("PRAGMA foreign_key_check").Step())
    {
        report["database"] = "damaged";
        issue("INVALID_DATABASE", "", "preserve_and_restore_backup");
        return report;
    }
    report["database"] = "ok";
    auto installs = db.Prepare(
        "SELECT i.id,i.executable,j.installation_id FROM installations i "
        "JOIN editions e ON e.id=i.edition_id LEFT JOIN restore_journal j "
        "ON j.installation_id=i.id JOIN accessible_games g ON g.id=e.game_id WHERE ?1='' OR e.game_id=?1");
    installs.Bind(1, game);
    while (installs.Step())
    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(FromUtf8(installs.Text(1)), ec))
        {
            issue("EXECUTABLE_NOT_FOUND", installs.Text(0), "game.relocate", true);
        }
        if (!installs.Text(2).empty())
        {
            issue("RESTORE_PENDING", installs.Text(0), "save.recover");
        }
    }
    const save::Objects objects(file);
    std::set<std::string> verified;
    auto snaps = db.Prepare("SELECT s.id FROM snapshots s JOIN editions e ON e.id=s.edition_id "
                            "JOIN accessible_games g ON g.id=e.game_id WHERE ?1='' OR e.game_id=?1");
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
            issue(error.code, snaps.Text(0), "sync.download", error.retryable);
        }
        catch (const Json::exception&)
        {
            issue("INVALID_DOCUMENT", snaps.Text(0), "sync.download");
        }
    }
    report["objects_checked"] = verified.size();
    if (!remote.empty())
    {
        // 只在显式指定目标时检查外部服务，不触发同步或队列重试。
        const auto status = Sync(file).Inspect(remote);
        if (const auto* error = std::get_if<Error>(&status))
        {
            issue(error->code, "", "sync.inspect", error->retryable);
        }
        else
        {
            report["remote"] = std::get<Json>(status);
        }
    }
    return report;
}
} // namespace atri::automation
