#include "application/store.hpp"

#include "application/backups.hpp"
#include "core/path.hpp"

#include <chrono>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace atri::storage
{
namespace fs = std::filesystem;

namespace
{
thread_local fs::path localFile;
}

LocalProcessing::LocalProcessing(const fs::path& file) : previous_(std::move(localFile))
{
    localFile = file;
}

LocalProcessing::~LocalProcessing()
{
    localFile = std::move(previous_);
}

// 已经完成的批量任务和幂等回执可能保留隐藏前的结果，在读取时复查。
bool ContainsPrivateData(Database& db, const std::string& document)
{
    if (document.empty() || !db.Prepare("SELECT 1 FROM games WHERE hidden=1 LIMIT 1").Step())
    {
        return false;
    }
    auto q = db.Prepare("SELECT 1 FROM private_ids WHERE instr(?1,id)>0 LIMIT 1");
    q.Bind(1, document);
    return q.Step();
}

void CheckLocalDatabase(const fs::path& file)
{
    if (file.empty() || file.filename().empty())
    {
        throw Error(2, "INVALID_DATABASE_PATH", "必须指定本地数据库文件");
    }
#ifdef _WIN32
    // WAL 的共享状态要求所有打开数据库的进程位于同一主机。
    const auto isRemote = [](const fs::path& path)
    {
        return path.native().starts_with(L"\\\\") || GetDriveTypeW(path.root_path().c_str()) == DRIVE_REMOTE;
    };
    if (isRemote(fs::absolute(file)) || isRemote(fs::weakly_canonical(file)))
    {
        throw Error(2, "REMOTE_DATABASE", "活动数据库需要本地目录，网络共享请作为同步目标");
    }
#endif
}

Database OpenLibrary(const fs::path& file, Access access)
{
    using namespace std::chrono_literals;
    // 并发首次切换 WAL 时，SQLite 可能不调用 busy handler 就返回 BUSY。
    // 只在执行用户操作前重开连接，防止重放已经提交的写入。
    const auto start = std::chrono::steady_clock::now();
    for (auto delay = 10ms;; delay *= 2)
    {
        try
        {
            const bool protect = access == Access::Write || (access == Access::Create && fs::exists(file));
            Database db(file, access);
            if (protect)
            {
                MaintainBackups(file, db);
            }
            if (!file.empty() && localFile == file)
            {
                db.Execute("CREATE TEMP VIEW accessible_games AS SELECT * FROM main.games");
            }
            return db;
        }
        catch (const Error& error)
        {
            if (!error.retryable || delay > 160ms || std::chrono::steady_clock::now() - start > 500ms)
            {
                throw;
            }
            std::this_thread::sleep_for(delay);
        }
    }
}

std::string RequireText(const std::string& value)
{
    const auto start = value.find_first_not_of(" \t\r\n");
    if (start == std::string::npos || value.find('\0') != std::string::npos)
    {
        throw Error(2, "INVALID_TEXT", "字段不能为空或包含空字符");
    }
    return value.substr(start, value.find_last_not_of(" \t\r\n") - start + 1);
}

std::string PathKey(const fs::path& path)
{
#ifdef _WIN32
    // 把同一程序在 Windows 下的不同大小写写法视为一个安装实例。
    auto value = path.native();
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.c_str(), static_cast<int>(value.size()),
                       value.data(), static_cast<int>(value.size()), nullptr, nullptr, 0))
    {
        throw Error(9, "INVALID_PATH", "无法规范化程序路径");
    }
    return Utf8(value);
#else
    return Utf8(path);
#endif
}

void Touch(Database& db, const std::string& id)
{
    auto update = db.Prepare("UPDATE games SET revision=revision+1,"
                             "updated_at=strftime('%Y-%m-%dT%H:%M:%fZ','now') WHERE id=?");
    update.Bind(1, id);
    update.Step();
}
} // namespace atri::storage
