#include "database/database.hpp"

#include "core/result.hpp"

#include <array>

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

std::string Utf8(const std::filesystem::path& path)
{
    const auto bytes = path.u8string();
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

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
    return value ? reinterpret_cast<const char*>(value) : "";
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
    if (Scalar("PRAGMA user_version") == 0)
    {
        Transaction transaction(*this);
        // 等待写锁期间，另一个客户端可能已经完成首次初始化。
        CheckIdentity();
        if (Scalar("PRAGMA user_version") == 0)
        {
            Execute(schema);
            auto device = Prepare("INSERT INTO devices(id) VALUES(?)");
            device.Bind(1, NewId());
            device.Step();
        }
        transaction.Commit();
    }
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
    if (info.Number(1) != schema_version)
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
