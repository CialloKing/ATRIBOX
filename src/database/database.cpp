#include "database/database.hpp"

#include "core/path.hpp"
#include "core/result.hpp"

#include <array>
#include <chrono>

namespace atri
{
namespace
{
constexpr auto schema = R"sql(
CREATE TABLE devices (
    id TEXT PRIMARY KEY
) STRICT;

CREATE TABLE games (
    id TEXT PRIMARY KEY,
    title TEXT NOT NULL CHECK(length(trim(title)) > 0),
    status TEXT NOT NULL DEFAULT 'unplayed' CHECK(status IN
        ('unplayed','wishlist','playing','completed','paused','dropped')),
    revision INTEGER NOT NULL DEFAULT 1 CHECK(revision > 0),
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    deleted_at TEXT
) STRICT;

CREATE TABLE editions (
    id TEXT PRIMARY KEY,
    game_id TEXT NOT NULL REFERENCES games(id),
    name TEXT NOT NULL CHECK(length(trim(name)) > 0),
    UNIQUE(game_id, name)
) STRICT;

CREATE TABLE installations (
    id TEXT PRIMARY KEY,
    edition_id TEXT NOT NULL REFERENCES editions(id),
    device_id TEXT NOT NULL REFERENCES devices(id),
    executable TEXT NOT NULL,
    path_key TEXT NOT NULL,
    UNIQUE(device_id, path_key)
) STRICT;

CREATE INDEX visible_games ON games(title COLLATE NOCASE, id) WHERE deleted_at IS NULL;
CREATE INDEX edition_paths ON installations(edition_id);
PRAGMA application_id=1096045129;
PRAGMA user_version=1;
)sql";

constexpr auto metadataSchema = R"sql(
CREATE TABLE external_ids (
    game_id TEXT NOT NULL REFERENCES games(id),
    source TEXT NOT NULL,
    external_id TEXT NOT NULL,
    PRIMARY KEY(game_id,source),
    UNIQUE(source,external_id)
) STRICT;
CREATE TABLE metadata_fields (
    game_id TEXT NOT NULL REFERENCES games(id),
    field TEXT NOT NULL,
    source TEXT NOT NULL,
    value TEXT NOT NULL,
    locked INTEGER NOT NULL DEFAULT 0 CHECK(locked IN (0,1)),
    PRIMARY KEY(game_id,field,source)
) STRICT;
CREATE TABLE steam_apps (
    installation_id TEXT PRIMARY KEY REFERENCES installations(id) ON DELETE CASCADE,
    app_id INTEGER NOT NULL CHECK(app_id BETWEEN 1 AND 4294967295)
) STRICT;
)sql";

void Check(int rc)
{
    if (rc == SQLITE_OK)
    {
        return;
    }
    if (rc == SQLITE_BUSY || rc == SQLITE_LOCKED)
    {
        throw Error(13, "DATABASE_BUSY", "数据库正忙，请稍后重试", true);
    }
    if (rc == SQLITE_NOTADB || rc == SQLITE_CORRUPT)
    {
        throw Error(11, "INVALID_DATABASE", "无法识别数据库或数据库已损坏");
    }
    throw Error(9, "DATABASE_ERROR", sqlite3_errstr(rc));
}
} // namespace

std::string NewId()
{
    std::array<unsigned char, 16> bytes;
    sqlite3_randomness(static_cast<int>(bytes.size()), bytes.data());
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    constexpr auto digits = "0123456789abcdef";
    std::string result;
    result.reserve(36);
    for (const auto byte : bytes)
    {
        if (result.size() == 8 || result.size() == 13 || result.size() == 18 || result.size() == 23)
        {
            result += '-';
        }
        result += digits[byte >> 4];
        result += digits[byte & 15];
    }
    return result;
}

Statement::Statement(sqlite3* db, const char* sql) : stmt_(nullptr, sqlite3_finalize)
{
    sqlite3_stmt* raw = nullptr;
    Check(sqlite3_prepare_v2(db, sql, -1, &raw, nullptr));
    stmt_.reset(raw);
}

void Statement::Bind(int index, const std::string& value)
{
    Check(sqlite3_bind_text64(stmt_.get(), index, value.data(), value.size(), SQLITE_TRANSIENT, SQLITE_UTF8));
}

void Statement::Bind(int index, std::int64_t value)
{
    Check(sqlite3_bind_int64(stmt_.get(), index, value));
}

bool Statement::Step()
{
    const int rc = sqlite3_step(stmt_.get());
    if (rc != SQLITE_ROW && rc != SQLITE_DONE)
    {
        Check(rc);
    }
    return rc == SQLITE_ROW;
}

std::string Statement::Text(int column) const
{
    const auto* value = sqlite3_column_text(stmt_.get(), column);
    if (!value)
    {
        return "";
    }
    return std::string(reinterpret_cast<const char*>(value), sqlite3_column_bytes(stmt_.get(), column));
}

std::int64_t Statement::Number(int column) const
{
    return sqlite3_column_int64(stmt_.get(), column);
}

Database::Database(const std::filesystem::path& file, Access access) : db_(nullptr, sqlite3_close_v2)
{
    int flags = access == Access::Read ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE;
    if (access == Access::Create)
    {
        flags |= SQLITE_OPEN_CREATE;
        if (!file.parent_path().empty())
        {
            std::filesystem::create_directories(file.parent_path());
        }
    }
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(Utf8(file).c_str(), &raw, flags, nullptr);
    db_.reset(raw);
    Check(rc);
    Check(sqlite3_busy_timeout(raw, 2500));
    Execute("PRAGMA foreign_keys=ON; PRAGMA trusted_schema=OFF;");

    // 在改动日志模式之前确认文件属于当前应用，避免接管同名的其他数据库。
    CheckIdentity();
    if (access == Access::Read)
    {
        return;
    }
    Execute("PRAGMA journal_mode=WAL;");
    if (Version() < schema_version)
    {
        Upgrade(file);
    }
}

std::int64_t Database::Version()
{
    return Scalar("PRAGMA user_version");
}

void Database::Verify()
{
    CheckIdentity();
    auto integrity = Prepare("PRAGMA integrity_check");
    auto foreignKeys = Prepare("PRAGMA foreign_key_check");
    if (!integrity.Step() || integrity.Text(0) != "ok" || foreignKeys.Step())
    {
        throw Error(11, "INVALID_DATABASE", "数据库完整性或外键检查未通过");
    }
    // SQLite 的完整性检查不保证表和列符合应用协议。
    Prepare("SELECT g.id,g.title,g.status,g.revision,g.created_at,g.updated_at,g.deleted_at,"
            "e.id,e.name,i.id,i.executable,i.path_key FROM games g JOIN editions e ON e.game_id=g.id "
            "JOIN installations i ON i.edition_id=e.id JOIN devices d ON d.id=i.device_id LIMIT 0");
    if (Version() >= 2)
    {
        Prepare("SELECT game_id,source,external_id FROM external_ids LIMIT 0");
        Prepare("SELECT game_id,field,value,source,locked FROM metadata_fields LIMIT 0");
        Prepare("SELECT installation_id,app_id FROM steam_apps LIMIT 0");
    }
}

void Database::Backup(const std::filesystem::path& destination)
{
    if (std::filesystem::exists(destination))
    {
        throw Error(7, "BACKUP_EXISTS", "备份已经存在");
    }
    sqlite3* raw = nullptr;
    const int rc =
        sqlite3_open_v2(Utf8(destination).c_str(), &raw,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOFOLLOW, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> target(raw, sqlite3_close_v2);
    Check(rc);
    std::unique_ptr<sqlite3_backup, decltype(&sqlite3_backup_finish)> copy(
        sqlite3_backup_init(raw, "main", db_.get(), "main"), sqlite3_backup_finish);
    if (!copy)
    {
        Check(sqlite3_errcode(raw));
        throw Error(9, "BACKUP_FAILED", "无法创建一致的数据库备份");
    }
    const auto result = sqlite3_backup_step(copy.get(), -1);
    Check(sqlite3_backup_finish(copy.release()));
    if (result != SQLITE_DONE)
    {
        Check(result);
        throw Error(9, "BACKUP_FAILED", "数据库备份未完成");
    }
    // 副本需要能作为单文件移动，验证时也不应遗留暂存名的 WAL/SHM。
    Check(sqlite3_exec(raw, "PRAGMA journal_mode=DELETE", nullptr, nullptr, nullptr));
    target.reset();
    Database(destination, Access::Read).Verify();
}

void Database::Upgrade(const std::filesystem::path& file)
{
    namespace fs = std::filesystem;
    Transaction transaction(*this);
    // 获取写锁后复查，避免并发启动产生重复升级或在备份后漏掉一次编辑。
    CheckIdentity();
    const auto initial = Version();
    if (initial == schema_version)
    {
        transaction.Commit();
        return;
    }
    if (initial == 0)
    {
        Execute(schema);
        auto device = Prepare("INSERT INTO devices(id) VALUES(?)");
        device.Bind(1, NewId());
        device.Step();
    }
    else
    {
        const auto root = fs::absolute(file).parent_path();
        const auto folder = root / "backups";
        fs::create_directories(folder);
        if (fs::canonical(folder) != fs::canonical(root) / "backups")
        {
            throw Error(9, "BACKUP_FAILED", "备份目录已重定向，取消升级");
        }
        const auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
        const auto name = "upgrade-v" + std::to_string(initial) + "-" +
                          std::to_string(now.time_since_epoch().count()) + "-" + NewId();
        const auto staging = folder / (name + ".partial");
        // 不能从持有写事务的连接执行在线备份，另开只读连接读取已提交的 WAL。
        Database(file, Access::Read).Backup(staging);
        fs::rename(staging, folder / (name + ".db"));
    }
    if (Version() == 1)
    {
        Execute(metadataSchema);
        Execute("PRAGMA user_version=2");
    }
    Verify();
    transaction.Commit();
}

void Database::CheckIdentity()
{
    auto info = Prepare("SELECT application_id,user_version,EXISTS(SELECT 1 FROM sqlite_schema) "
                        "FROM pragma_application_id, pragma_user_version");
    if (!info.Step())
    {
        throw Error(11, "INVALID_DATABASE", "无法读取数据库标识");
    }
    if (info.Number(0) == 0 && info.Number(1) == 0 && info.Number(2) == 0)
    {
        return;
    }
    if (info.Number(0) != 0x41545249)
    {
        throw Error(11, "FOREIGN_DATABASE", "此数据库不属于 AtriBox");
    }
    if (info.Number(1) < 1 || info.Number(1) > schema_version)
    {
        throw Error(11, "UNSUPPORTED_SCHEMA", "当前程序不支持此数据库版本");
    }
}

std::int64_t Database::Scalar(const char* sql)
{
    auto query = Prepare(sql);
    if (!query.Step())
    {
        throw Error(11, "INVALID_DATABASE", "缺少数据库结构信息");
    }
    return query.Number(0);
}

Statement Database::Prepare(const char* sql)
{
    return Statement(db_.get(), sql);
}

void Database::Execute(const char* sql)
{
    Check(sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr));
}

Transaction::Transaction(Database& database) : database_(database)
{
    database_.Execute("BEGIN IMMEDIATE");
}

Transaction::~Transaction()
{
    if (pending_)
    {
        // 回滚不能覆盖触发栈展开的原始失败，连接关闭时 SQLite 仍会撤销未提交事务。
        sqlite3_exec(database_.db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
    }
}

void Transaction::Commit()
{
    database_.Execute("COMMIT");
    pending_ = false;
}
} // namespace atri
