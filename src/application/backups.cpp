#include "application/backups.hpp"
#include "application/save_internal.hpp"
#include "core/formats.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>

namespace atri
{
namespace
{
using Json = DatabaseBackups::Json;
namespace fs = std::filesystem;
using namespace std::chrono;

fs::path Folder(const fs::path& file)
{
    return Below(file.parent_path(), Utf8(file.filename()) + ".backups");
}

template <class Work> Result<Json> Run(const fs::path& file, Work work)
{
    try
    {
        storage::CheckLocalDatabase(file);
        const auto path = fs::absolute(file).lexically_normal();
        CheckPath(path);
        return work(path);
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "BACKUP_IO_FAILED", "请检查备份目录、目标权限和磁盘空间");
    }
}

std::int64_t Now()
{
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

Json Describe(const std::string& kind, std::int64_t time, const Content& content)
{
    Json info;
    info["id"] = std::to_string(time) + "-" + kind + "-" + content.digest;
    info["created_ms"] = time;
    info["kind"] = kind;
    info["bytes"] = content.size;
    info["digest"] = content.digest;
    return info;
}

Json Entries(const fs::path& folder)
{
    auto list = Json::array();
    if (!fs::exists(folder))
    {
        return list;
    }
    for (const auto& entry : fs::directory_iterator(folder))
    {
        const auto& path = entry.path();
        const auto name = Utf8(path.stem());
        const auto first = name.find('-');
        const auto separator = name.rfind('-');
        if (path.extension() != ".db" || first != 13 || first == separator)
        {
            continue;
        }
        const auto kind = name.substr(first + 1, separator - first - 1);
        const auto digest = name.substr(separator + 1);
        std::int64_t time = 0;
        const auto end = name.data() + first;
        if (std::from_chars(name.data(), end, time).ptr != end || time < 1000000000000LL ||
            (kind != "manual" && kind != "daily" && kind != "weekly" && kind != "upgrade") ||
            !ValidDigest(digest) || Redirected(path) || !entry.is_regular_file() ||
            fs::hard_link_count(path) != 1)
        {
            continue;
        }
        list.push_back(Describe(kind, time, Content(digest, entry.file_size())));
    }
    std::sort(list.begin(), list.end(),
              [](const Json& a, const Json& b)
              {
                  return a.at("id") > b.at("id");
              });
    return list;
}

void VerifyCopy(const fs::path& path, const Json& info)
{
    if (info.at("digest") != HashFile(path).digest)
    {
        throw Error(11, "DAMAGED_BACKUP", "数据库备份摘要不匹配，请选择其他副本");
    }
    Database(path, Access::Read).Verify(true);
}

Json Publish(Database& db, const fs::path& folder, const std::string& kind, std::size_t keep)
{
    fs::create_directories(folder);
    const auto stage = Below(folder, NewId() + ".partial");
    Json info;
    try
    {
        db.BackupTo(stage);
        Database(stage, Access::Read).Verify(true);
        info = Describe(kind, Now(), HashFile(stage));
        const auto target = Below(folder, info.at("id").get<std::string>() + ".db");
        fs::rename(stage, target);
    }
    catch (...)
    {
        std::error_code ignored;
        fs::remove(stage, ignored);
        throw;
    }
    // 只在新副本发布后轮换同一组。未知文件、损坏证据和手动保留的备份都不删除。
    if (keep)
    {
        std::size_t count = 0;
        for (const auto& old : Entries(folder))
        {
            if (old.at("kind") != kind || ++count <= keep || old.at("id") == info.at("id"))
            {
                continue;
            }
            const auto path = Below(folder, old.at("id").get<std::string>() + ".db");
            if (old.at("digest") == HashFile(path).digest)
            {
                fs::remove(path);
            }
        }
    }
    return info;
}

void PrepareRecoveredDatabase(const fs::path& file)
{
    Database db(file, Access::Write);
    Transaction transaction(db);
    // 旧副本不能复活已撤销的访问权、重放中断的任务或把当前游戏当作旧进程继续计时。
    db.Execute(R"sql(
        UPDATE grants SET revoked=1;
        UPDATE launch_presets SET approval='';
        UPDATE installations SET default_preset='direct',launch_requested=0;
        UPDATE approvals SET state='denied' WHERE state IN ('pending','approved');
        DELETE FROM private_sync;
        DELETE FROM bangumi_account;
        DELETE FROM transfers;
        DELETE FROM sync_events;
        UPDATE remotes SET options=json_set(options,'$.trigger','normal','$.startup','off','$.shutdown','off',
            '$.interval','off','$.game_exit','off','$.changes','both') WHERE json_extract(options,'$.trigger') IN ('retry','changes');
        UPDATE tasks SET state='cancelled' WHERE state IN ('queued','running','paused');
        UPDATE sessions SET state='interrupted',processes='',revision=revision+1 WHERE state='running';
        UPDATE save_rules SET activity='idle';
    )sql");
    transaction.Commit();
    db.Verify(true);
}

// 数据库记录指向独立的本地文件。只复制该副本实际引用的内容，允许原档案部分丢失。
std::size_t CopyAssets(const fs::path& profile, const fs::path& file)
{
    Database db(file, Access::Read);
    std::size_t missing = 0;
    auto copy = [&](const std::string& relative, bool optional, const std::string& digest)
    {
        const auto source = Below(profile, relative);
        if (!fs::is_regular_file(source))
        {
            missing += !optional;
            return;
        }
        const auto target = Below(file.parent_path(), relative);
        fs::create_directories(target.parent_path());
        fs::copy_file(source, target);
        if (!digest.empty() && HashFile(target).digest != digest)
        {
            fs::remove(target);
            ++missing;
        }
    };
    auto objects = db.Prepare("SELECT DISTINCT json_extract(value,'$.digest') FROM snapshots, "
                              "json_each(manifest,'$.entries')");
    while (objects.Step())
    {
        const auto digest = objects.Text(0);
        if (!ValidDigest(digest))
        {
            throw Error(11, "INVALID_DIGEST", "快照清单中的摘要无效");
        }
        copy("objects/" + digest.substr(0, 2) + "/" + digest, false, digest);
    }
    auto images = db.Prepare("SELECT id,0 FROM screenshots UNION ALL SELECT id,1 FROM games");
    while (images.Step())
    {
        const bool cover = images.Number(1) != 0;
        const auto id = images.Text(0);
        RequireComponent(id);
        copy((cover ? "covers/" : "screenshots/") + id + ".png", cover, "");
    }
    return missing;
}
} // namespace

DatabaseBackups::DatabaseBackups(std::filesystem::path file) : file_(std::move(file))
{
}

Result<bool> DatabaseBackups::Check() const
{
    auto result = storage::Invoke(file_, Access::Read,
                                  [](Database& db)
                                  {
                                      db.Verify(false);
                                      return true;
                                  });
    if (const auto* error = std::get_if<Error>(&result); error && error->code == "GAME_NOT_FOUND")
    {
        return false;
    }
    return result;
}

Result<DatabaseBackups::Json> DatabaseBackups::List() const
{
    return Run(file_,
               [](const fs::path& file)
               {
                   return Entries(Folder(file));
               });
}

Result<DatabaseBackups::Json> DatabaseBackups::Create(bool beforeUpgrade) const
{
    return Run(file_,
               [&](const fs::path& file)
               {
                   if (!fs::is_regular_file(file))
                   {
                       throw Error(3, "DATABASE_NOT_FOUND", "没有可备份的数据库");
                   }
                   save::ScopeLock lock(file, "database.backup");
                   Database db(file, Access::Read);
                   return Publish(db, Folder(file), beforeUpgrade ? "upgrade" : "manual",
                                  beforeUpgrade ? 3 : 0);
               });
}

Result<DatabaseBackups::Json> DatabaseBackups::Restore(const std::string& id, const fs::path& directory,
                                                       bool preview, bool confirmed) const
{
    return Run(file_,
               [&](const fs::path& file)
               {
                   if (directory.empty() || preview == confirmed)
                   {
                       throw Error(6, "CONFIRMATION_REQUIRED", "请预览或确认恢复到新档案");
                   }
                   const auto target = fs::absolute(directory).lexically_normal();
                   storage::CheckLocalDatabase(target / "atri.db");
                   CheckPath(target);
                   if (fs::exists(target) || !fs::is_directory(target.parent_path()))
                   {
                       throw Error(7, "DESTINATION_UNAVAILABLE", "请选择已有本地目录下尚不存在的新目录");
                   }
                   const auto folder = Folder(file);
                   const auto list = Entries(folder);
                   const auto item = std::find_if(list.begin(), list.end(),
                                                  [&](const Json& entry)
                                                  {
                                                      return entry.at("id") == id;
                                                  });
                   if (item == list.end())
                   {
                       throw Error(3, "BACKUP_NOT_FOUND", "未找到该数据库备份");
                   }
                   const auto source = Below(folder, id + ".db");
                   auto result = *item;
                   result["directory"] = Utf8(target);
                   result["preview"] = preview;
                   result["schema_version"] = database_schema_version;
                   if (preview)
                   {
                       VerifyCopy(source, result);
                       return result;
                   }
                   // 在同一卷完整暂存后再发布。原库及 WAL 即使无法打开，也不参与恢复事务。
                   const auto stage = Below(target.parent_path(), NewId() + ".partial");
                   if (!fs::create_directory(stage))
                   {
                       throw Error(9, "BACKUP_IO_FAILED", "无法创建恢复暂存目录");
                   }
                   try
                   {
                       const auto copy = stage / "atri.db";
                       fs::copy_file(source, copy);
                       VerifyCopy(copy, result);
                       PrepareRecoveredDatabase(copy);
                       result["missing_assets"] = CopyAssets(file.parent_path(), copy);
                       if (fs::exists(target))
                       {
                           throw Error(7, "DESTINATION_UNAVAILABLE", "恢复目标已存在");
                       }
                       PublishNew(stage, target);
                   }
                   catch (...)
                   {
                       std::error_code ignored;
                       fs::remove_all(stage, ignored);
                       throw;
                   }
                   return result;
               });
}

void storage::MaintainBackups(const fs::path& file, Database& db)
{
    const auto today = floor<days>(system_clock::now());
    static thread_local sys_days checked;
    static thread_local fs::path lastFile;
    if (today == checked && file == lastFile)
    {
        return;
    }
    const auto monday = today - (weekday(today) - Monday);
    // 后台计时和存档不能因备份盘满而停止。失败后下次写入重试，手动备份返回具体错误。
    auto result =
        Run(file,
            [&](const fs::path& path)
            {
                const auto folder = Folder(path);
                const auto due = [](const Json& list, const std::string& kind, sys_days start)
                {
                    return std::none_of(
                        list.begin(), list.end(),
                        [&](const Json& entry)
                        {
                            return entry.at("kind") == kind &&
                                   entry.at("created_ms") >=
                                       duration_cast<milliseconds>(start.time_since_epoch()).count();
                        });
                };
                auto list = Entries(folder);
                if (due(list, "daily", today) || due(list, "weekly", monday))
                {
                    save::ScopeLock lock(path, "database.backup");
                    list = Entries(folder);
                    if (due(list, "daily", today))
                    {
                        Publish(db, folder, "daily", 7);
                    }
                    if (due(list, "weekly", monday))
                    {
                        Publish(db, folder, "weekly", 4);
                    }
                }
                return Json(true);
            });
    if (std::holds_alternative<Json>(result))
    {
        lastFile = file;
        checked = today;
    }
}
} // namespace atri
