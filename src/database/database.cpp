#include "database/database.hpp"

#include "core/content.hpp"
#include "core/formats.hpp"
#include "core/path.hpp"
#include "core/result.hpp"
#include "platform/portable.hpp"

#include <array>

namespace atri
{
namespace
{
// VS 2022 限制单个字符串字面量的长度。按表分段，编译期拼接后仍使用同一份建表脚本。
constexpr auto schema = R"sql(
CREATE TABLE devices (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL DEFAULT '' COLLATE NOCASE UNIQUE,
    active INTEGER NOT NULL DEFAULT 0 CHECK(active IN (0,1))
) STRICT;
CREATE UNIQUE INDEX one_active_device ON devices(active) WHERE active=1;
CREATE VIEW current_device AS SELECT id,name FROM devices WHERE active=1;

CREATE TABLE games (
    id TEXT PRIMARY KEY,
    title TEXT NOT NULL CHECK(length(trim(title)) > 0),
    status TEXT NOT NULL DEFAULT 'unplayed' CHECK(status IN
        ('unplayed','wishlist','playing','completed','paused','dropped')),
    revision INTEGER NOT NULL DEFAULT 1 CHECK(revision > 0),
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    updated_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    hidden INTEGER NOT NULL DEFAULT 0 CHECK(hidden IN (0,1)),
    deleted_at TEXT
) STRICT;

CREATE VIEW accessible_games AS SELECT * FROM games WHERE hidden=0;
CREATE TABLE collections (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL COLLATE NOCASE UNIQUE,
    position INTEGER NOT NULL
) STRICT;
INSERT INTO collections VALUES('favorites','',0);
CREATE TABLE collection_members (
    collection_id TEXT NOT NULL REFERENCES collections(id) ON DELETE CASCADE,
    game_id TEXT NOT NULL REFERENCES games(id),
    position INTEGER NOT NULL,
    PRIMARY KEY(collection_id,game_id)
) STRICT;
CREATE INDEX collection_order ON collection_members(collection_id,position);

CREATE TABLE privacy (
    singleton INTEGER PRIMARY KEY CHECK(singleton=1),
    generation INTEGER NOT NULL DEFAULT 0,
    verifier TEXT NOT NULL
) STRICT;
CREATE TABLE bangumi_account (
    singleton INTEGER PRIMARY KEY CHECK(singleton=1),
    user_id INTEGER NOT NULL CHECK(user_id>0),
    generation TEXT NOT NULL,
    write_fields TEXT NOT NULL DEFAULT '[]'
) STRICT;
CREATE TABLE bangumi_baselines (
    account INTEGER NOT NULL DEFAULT 1 REFERENCES bangumi_account(singleton) ON DELETE CASCADE,
    game_id TEXT NOT NULL REFERENCES games(id),
    subject_id TEXT NOT NULL,
    field TEXT NOT NULL CHECK(field IN ('status','rating','comment','tags')),
    digest TEXT NOT NULL,
    PRIMARY KEY(game_id,subject_id,field)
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
    launch_requested INTEGER NOT NULL DEFAULT 0,
    default_preset TEXT NOT NULL DEFAULT 'direct',
    last_preset TEXT NOT NULL DEFAULT '',
    UNIQUE(device_id, path_key)
) STRICT;

CREATE INDEX visible_games ON games(title COLLATE NOCASE, id) WHERE deleted_at IS NULL;
CREATE INDEX edition_paths ON installations(edition_id);
CREATE VIEW local_installations AS SELECT * FROM installations WHERE device_id=(SELECT id FROM current_device);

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

CREATE TABLE launch_presets (
    id TEXT PRIMARY KEY,
    installation_id TEXT NOT NULL REFERENCES installations(id) ON DELETE CASCADE,
    definition TEXT NOT NULL CHECK(json_valid(definition)),
    approval TEXT NOT NULL DEFAULT '',
    name TEXT GENERATED ALWAYS AS (json_extract(definition,'$.name')) STORED NOT NULL,
    UNIQUE(installation_id, name)
) STRICT;

CREATE TABLE tracked_programs (
    installation_id TEXT NOT NULL REFERENCES installations(id) ON DELETE CASCADE,
    executable TEXT NOT NULL,
    path_key TEXT NOT NULL,
    PRIMARY KEY(installation_id,path_key)
) STRICT;
CREATE INDEX tracked_paths ON tracked_programs(path_key);
CREATE VIEW local_programs AS SELECT * FROM tracked_programs WHERE installation_id IN (SELECT id FROM local_installations);

CREATE TABLE watched_roots (
    id TEXT PRIMARY KEY,
    device_id TEXT NOT NULL REFERENCES devices(id),
    path_key TEXT NOT NULL,
    root TEXT NOT NULL,
    depth INTEGER NOT NULL CHECK(depth BETWEEN 0 AND 32),
    ignored TEXT NOT NULL,
    steam INTEGER NOT NULL,
    state TEXT NOT NULL DEFAULT 'pending',
    matches TEXT NOT NULL DEFAULT '[]',
    UNIQUE(device_id,path_key)
) STRICT;

CREATE TABLE sessions (
    id TEXT PRIMARY KEY,
    installation_id TEXT REFERENCES installations(id) ON DELETE SET NULL,
    edition_id TEXT NOT NULL REFERENCES editions(id),
    device_id TEXT NOT NULL,
    started_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    checked_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    elapsed_ms INTEGER NOT NULL DEFAULT 0 CHECK(elapsed_ms >= 0),
    pauses TEXT NOT NULL DEFAULT '[]' CHECK(json_valid(pauses) AND json_type(pauses)='array'),
    state TEXT NOT NULL DEFAULT 'running' CHECK(state IN ('running','completed','interrupted','deleted')),
    deleted_by TEXT CHECK(deleted_by IS NULL OR (state='deleted' AND length(deleted_by)=36)),
    source_remote TEXT NOT NULL DEFAULT '',
    revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0),
    tick_ms INTEGER NOT NULL DEFAULT 0,
    processes TEXT NOT NULL DEFAULT ''
) STRICT;
CREATE UNIQUE INDEX running_sessions ON sessions(edition_id,device_id) WHERE state='running';
CREATE INDEX edition_sessions ON sessions(edition_id,started_at);
CREATE TABLE session_edits (
    session_id TEXT NOT NULL REFERENCES sessions(id),
    revision INTEGER NOT NULL,
    elapsed_ms INTEGER NOT NULL,
    state TEXT NOT NULL,
    edited_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    PRIMARY KEY(session_id,revision)
) STRICT;
CREATE TABLE rule_catalog (
    engine TEXT NOT NULL,
    marker TEXT NOT NULL,
    candidate TEXT NOT NULL,
    PRIMARY KEY(engine,marker,candidate)
) STRICT;
INSERT INTO rule_catalog VALUES
    ('KiriKiri','data.xp3','savedata'),('RenPy','renpy','game/saves'),
    ('SiglusEngine','SiglusEngine.exe','SAVEDATA'),('RealLive','RealLive.exe','SAVEDATA'),
    ('BGI','BGI.exe','UserData'),('Artemis','system.ari','save'),
    ('NScripter','nscript.dat','save'),('Unity','UnityPlayer.dll','SaveData'),
    ('RPG Maker','www/js/rpg_core.js','www/save'),('RPG Maker','js/rmmz_core.js','save'),
    ('TyranoScript','tyrano','savedata'),('NW.js','nw.dll','save');
CREATE TABLE save_rules (
    installation_id TEXT PRIMARY KEY REFERENCES installations(id) ON DELETE CASCADE,
    revision INTEGER NOT NULL CHECK(revision>0),
    definition TEXT NOT NULL CHECK(json_valid(definition)),
    activity TEXT NOT NULL DEFAULT 'idle' CHECK(activity IN ('idle','playing','pending')),
    event INTEGER NOT NULL DEFAULT 0,
    last_result TEXT NOT NULL DEFAULT ''
) STRICT;
CREATE TABLE snapshots (
    id TEXT PRIMARY KEY,
    edition_id TEXT NOT NULL REFERENCES editions(id),
    source_remote TEXT NOT NULL DEFAULT '',
    manifest TEXT NOT NULL CHECK(json_valid(manifest)),
    created_at TEXT GENERATED ALWAYS AS (json_extract(manifest,'$.created_at')) STORED,
    name TEXT NOT NULL DEFAULT '',
    note TEXT NOT NULL DEFAULT '',
    locked INTEGER NOT NULL DEFAULT 0 CHECK(locked IN (0,1)),
    revision INTEGER NOT NULL DEFAULT 1 CHECK(revision>0)
) STRICT;
CREATE INDEX snapshot_time ON snapshots(edition_id,created_at);
CREATE TABLE snapshot_removals (
    id TEXT PRIMARY KEY,
    edition_id TEXT NOT NULL REFERENCES editions(id),
    source_remote TEXT NOT NULL DEFAULT '',
    parent_id TEXT NOT NULL,
    revision INTEGER NOT NULL CHECK(revision>1),
    deleted_by TEXT NOT NULL
) STRICT;
CREATE INDEX removed_edition ON snapshot_removals(edition_id);
CREATE TABLE save_heads (
    device_id TEXT NOT NULL REFERENCES devices(id),
    edition_id TEXT NOT NULL REFERENCES editions(id),
    snapshot_id TEXT NOT NULL REFERENCES snapshots(id),
    PRIMARY KEY(device_id,edition_id)
) STRICT;
CREATE TABLE restore_journal (
    edition_id TEXT PRIMARY KEY REFERENCES editions(id),
    installation_id TEXT NOT NULL REFERENCES installations(id),
    previous_id TEXT NOT NULL REFERENCES snapshots(id),
    target_id TEXT NOT NULL REFERENCES snapshots(id),
    rule_revision INTEGER NOT NULL,
    steps TEXT NOT NULL DEFAULT '[]'
) STRICT;
)sql"
                        R"sql(
CREATE TABLE remotes (
    id TEXT PRIMARY KEY,
    name TEXT NOT NULL UNIQUE,
    kind TEXT NOT NULL,
    location TEXT NOT NULL UNIQUE,
    repository_id TEXT NOT NULL DEFAULT '',
    options TEXT NOT NULL DEFAULT '{}' CHECK(json_valid(options)),
    keep INTEGER NOT NULL CHECK(keep BETWEEN 1 AND 10000)
) STRICT;
CREATE TABLE sync_routes (
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    game_id TEXT NOT NULL REFERENCES games(id),
    direction TEXT NOT NULL CHECK(direction IN ('both','upload','download','disabled')),
    scope TEXT NOT NULL CHECK(scope IN ('both','sessions','saves')),
    trigger TEXT NOT NULL CHECK(trigger IN ('inherit','manual')),
    PRIMARY KEY(remote_id,game_id)
) STRICT;
CREATE TABLE sync_bindings (
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    edition_id TEXT NOT NULL REFERENCES editions(id),
    remote_game TEXT NOT NULL,
    remote_edition TEXT NOT NULL,
    PRIMARY KEY(remote_id,edition_id),
    UNIQUE(remote_id,remote_edition)
) STRICT;
CREATE TABLE snapshot_sync (
    snapshot_id TEXT NOT NULL REFERENCES snapshots(id) ON DELETE CASCADE,
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    state TEXT NOT NULL CHECK(state IN ('present','expired','deleted')),
    checked_at TEXT NOT NULL,
    PRIMARY KEY(snapshot_id,remote_id)
) STRICT;
CREATE INDEX snapshot_sync_target ON snapshot_sync(remote_id);

CREATE TABLE private_sync (
    game_id TEXT NOT NULL REFERENCES games(id),
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    PRIMARY KEY(game_id,remote_id)
) STRICT;
CREATE TABLE reviews (
    game_id TEXT PRIMARY KEY REFERENCES games(id),
    rating INTEGER NOT NULL CHECK(rating BETWEEN 0 AND 10),
    note TEXT NOT NULL,
    comment TEXT NOT NULL DEFAULT ''
) STRICT;
CREATE TABLE personal_tags (
    game_id TEXT NOT NULL REFERENCES games(id),
    tag TEXT NOT NULL CHECK(length(trim(tag))>0),
    PRIMARY KEY(game_id,tag)
) STRICT;
CREATE TABLE routes (
    id TEXT PRIMARY KEY,
    game_id TEXT NOT NULL REFERENCES games(id),
    name TEXT NOT NULL,
    status TEXT NOT NULL CHECK(status IN ('unplayed','playing','completed','paused','dropped')),
    played_on TEXT NOT NULL,
    rating INTEGER NOT NULL CHECK(rating BETWEEN 0 AND 10),
    note TEXT NOT NULL,
    spoiler INTEGER NOT NULL CHECK(spoiler IN (0,1)),
    snapshot_id TEXT REFERENCES snapshots(id),
    UNIQUE(game_id,name)
) STRICT;
CREATE TABLE screenshots (
    id TEXT PRIMARY KEY,
    game_id TEXT NOT NULL REFERENCES games(id),
    snapshot_id TEXT NOT NULL DEFAULT '',
    digest TEXT NOT NULL CHECK(length(digest)=64),
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    spoiler INTEGER NOT NULL DEFAULT 0 CHECK(spoiler IN (0,1)),
    background INTEGER NOT NULL DEFAULT 0 CHECK(background IN (0,1) AND background+spoiler<=1),
    bytes INTEGER NOT NULL CHECK(bytes>0)
) STRICT;
CREATE INDEX gallery ON screenshots(game_id,created_at);
CREATE INDEX screenshot_links ON screenshots(snapshot_id) WHERE snapshot_id<>'';
CREATE UNIQUE INDEX single_background ON screenshots(game_id) WHERE background=1;

CREATE VIEW private_ids AS
    WITH private_games AS (SELECT id FROM games WHERE hidden=1),
         private_editions AS (SELECT id FROM editions WHERE game_id IN private_games)
    SELECT id FROM private_games
    UNION ALL SELECT id FROM private_editions
    UNION ALL SELECT id FROM installations WHERE edition_id IN private_editions
    UNION ALL SELECT id FROM sessions WHERE edition_id IN private_editions
    UNION ALL SELECT id FROM snapshots WHERE edition_id IN private_editions
    UNION ALL SELECT id FROM snapshot_removals WHERE edition_id IN private_editions
    UNION ALL SELECT id FROM screenshots WHERE game_id IN private_games
    UNION ALL SELECT id FROM routes WHERE game_id IN private_games
    UNION ALL SELECT remote_edition FROM sync_bindings WHERE edition_id IN private_editions
    UNION ALL SELECT remote_game FROM sync_bindings WHERE edition_id IN private_editions;

CREATE TABLE deliveries (
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    batch TEXT NOT NULL,
    PRIMARY KEY(remote_id,batch)
) STRICT;
CREATE TABLE library_sync (
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    game_id TEXT NOT NULL REFERENCES games(id),
    heads TEXT NOT NULL CHECK(json_valid(heads)),
    PRIMARY KEY(remote_id,game_id)
) STRICT;
CREATE TABLE transfers (
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    edition_id TEXT NOT NULL REFERENCES editions(id) ON DELETE CASCADE,
    module TEXT NOT NULL CHECK(module IN ('sessions','saves')),
    remote_edition TEXT NOT NULL DEFAULT '',
    attempts INTEGER NOT NULL DEFAULT 0,
    retry_after INTEGER NOT NULL DEFAULT 0,
    automatic INTEGER NOT NULL DEFAULT 0 CHECK(automatic IN (0,1)),
    ticket TEXT NOT NULL DEFAULT '',
    error TEXT NOT NULL DEFAULT '',
    dirty TEXT NOT NULL DEFAULT '{}' CHECK(json_valid(dirty)),
    synced_at INTEGER,
    incoming INTEGER,
    fork INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(remote_id,edition_id,module)
) STRICT;
CREATE INDEX transfer_due ON transfers(retry_after) WHERE retry_after>0;

CREATE TABLE sync_events (
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    event TEXT NOT NULL CHECK(event IN ('startup','shutdown','interval')),
    ticket TEXT NOT NULL,
    retry_after INTEGER NOT NULL,
    attempts INTEGER NOT NULL DEFAULT 0,
    PRIMARY KEY(remote_id,event)
) STRICT;
CREATE TABLE transfer_history (
    remote_id TEXT NOT NULL REFERENCES remotes(id) ON DELETE CASCADE,
    finished_at INTEGER NOT NULL DEFAULT (unixepoch()),
    games TEXT NOT NULL CHECK(json_valid(games)),
    uploaded INTEGER,
    downloaded INTEGER,
    retries INTEGER NOT NULL,
    error TEXT NOT NULL
) STRICT;
CREATE INDEX transfer_period ON transfer_history(finished_at,remote_id);

CREATE TABLE grants (
    id TEXT PRIMARY KEY,
    token_hash TEXT NOT NULL UNIQUE,
    scope TEXT NOT NULL,
    expires INTEGER NOT NULL,
    revoked INTEGER NOT NULL DEFAULT 0
) STRICT;
CREATE TABLE approvals (
    id TEXT PRIMARY KEY,
    actor TEXT NOT NULL REFERENCES grants(id),
    operation TEXT NOT NULL,
    fingerprint TEXT NOT NULL,
    preview TEXT NOT NULL,
    expires INTEGER NOT NULL,
    state TEXT NOT NULL CHECK(state IN ('pending','approved','denied','used'))
) STRICT;
CREATE TABLE receipts (
    actor TEXT NOT NULL,
    key_hash TEXT NOT NULL,
    fingerprint TEXT NOT NULL,
    state TEXT NOT NULL CHECK(state IN ('running','done','failed')),
    result TEXT,
    PRIMARY KEY(actor,key_hash)
) STRICT;
CREATE TABLE audit (
    id TEXT PRIMARY KEY,
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    actor TEXT NOT NULL,
    source TEXT NOT NULL,
    request_id TEXT NOT NULL,
    task_id TEXT NOT NULL,
    operation TEXT NOT NULL,
    object_id TEXT NOT NULL,
    fields TEXT NOT NULL,
    outcome TEXT NOT NULL
) STRICT;
CREATE TABLE undo (
    audit_id TEXT PRIMARY KEY REFERENCES audit(id),
    game_id TEXT NOT NULL REFERENCES games(id),
    revision INTEGER NOT NULL,
    previous TEXT NOT NULL
) STRICT;
CREATE TABLE tasks (
    id TEXT PRIMARY KEY,
    device_id TEXT NOT NULL REFERENCES devices(id),
    actor TEXT NOT NULL,
    source TEXT NOT NULL,
    state TEXT NOT NULL CHECK(state IN ('queued','running','paused','succeeded','failed','cancelled')),
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    fingerprint TEXT NOT NULL,
    submission TEXT NOT NULL UNIQUE
) STRICT;
CREATE TABLE task_items (
    task_id TEXT NOT NULL REFERENCES tasks(id) ON DELETE CASCADE,
    position INTEGER NOT NULL,
    request TEXT NOT NULL,
    privacy_generation INTEGER NOT NULL DEFAULT 0,
    result TEXT,
    ok INTEGER GENERATED ALWAYS AS (json_extract(result,'$.ok')) STORED,
    PRIMARY KEY(task_id,position)
) STRICT;
CREATE INDEX remaining_items ON task_items(task_id,ok,position);
CREATE TABLE events (
    sequence INTEGER PRIMARY KEY AUTOINCREMENT,
    created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),
    kind TEXT NOT NULL,
    object_id TEXT NOT NULL,
    game_id TEXT NOT NULL DEFAULT '',
    actor TEXT NOT NULL DEFAULT ''
) STRICT;

CREATE TRIGGER session_start AFTER INSERT ON sessions WHEN NEW.state='running' BEGIN
    INSERT INTO events(kind,object_id,game_id)
        SELECT 'session.started',NEW.id,game_id FROM editions WHERE id=NEW.edition_id;
END;
CREATE TRIGGER session_stop AFTER UPDATE OF state ON sessions
WHEN OLD.state='running' AND NEW.state<>'running' BEGIN
    INSERT INTO events(kind,object_id,game_id)
        SELECT 'session.stopped',NEW.id,game_id FROM editions WHERE id=NEW.edition_id;
END;
CREATE TRIGGER new_snapshot AFTER INSERT ON snapshots BEGIN
    INSERT INTO events(kind,object_id,game_id)
        SELECT 'save.created',NEW.id,game_id FROM editions WHERE id=NEW.edition_id;
END;
CREATE TRIGGER discovery AFTER UPDATE OF matches ON watched_roots WHEN NEW.matches<>OLD.matches BEGIN
    INSERT INTO events(kind,object_id) VALUES('library.discovered',NEW.id);
END;
CREATE TRIGGER task_state AFTER UPDATE OF state ON tasks WHEN NEW.state<>OLD.state BEGIN
    INSERT INTO events(kind,object_id,actor) VALUES('task.'||NEW.state,NEW.id,NEW.actor);
END;

PRAGMA application_id=1096045129;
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

auto Open(const std::string& name, int flags)
{
    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(name.c_str(), &raw, flags, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> connection(raw, sqlite3_close_v2);
    Check(rc);
    return connection;
}

std::string SchemaDigest(sqlite3* db)
{
    // 按对象排序，排除 SQLite 自建的索引、统计表和连接私有的临时视图。
    Statement objects(db, "SELECT type,name,tbl_name,sql FROM main.sqlite_schema "
                          "WHERE name NOT GLOB 'sqlite_*' ORDER BY type,name");
    std::string definitions;
    while (objects.Step())
    {
        for (int i = 0; i < 4; ++i)
        {
            definitions += objects.Text(i);
            definitions += '\0';
        }
    }
    return Digest(definitions);
}

const std::string& CurrentSchemaDigest()
{
    // 让 SQLite 用唯一的建表脚本生成参照。每个进程只建一次，规则种子数据不参与比较。
    static const auto digest = []()
    {
        const auto reference = Open(":memory:", SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE);
        Check(sqlite3_exec(reference.get(), schema, nullptr, nullptr, nullptr));
        return SchemaDigest(reference.get());
    }();
    return digest;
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

void Statement::Reset()
{
    // SQLite 保留参数绑定，调用者只需重新绑定发生变化的参数。
    Check(sqlite3_reset(stmt_.get()));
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
    db_ = Open(Utf8(file), flags);
    Check(sqlite3_busy_timeout(db_.get(), 2500));
    // 结构不符时直接关闭连接，不能把上次异常退出留下的 WAL 合并进原库。
    Check(sqlite3_db_config(db_.get(), SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr));
    Execute("PRAGMA foreign_keys=ON; PRAGMA trusted_schema=OFF;");
    if (const auto* root = std::get_if<std::filesystem::path>(&PortableRoot()); root && !root->empty())
    {
        // 仅影响当前连接的排序和临时表，避免 SQLite 把临时数据写到系统盘。
        Execute("PRAGMA temp_store=MEMORY;");
    }

    // 在改动日志模式之前确认文件属于当前应用，避免接管同名的其他数据库。
    const bool initialized = CheckIdentity();
    if (access == Access::Read)
    {
        Check(sqlite3_db_config(db_.get(), SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 0, nullptr));
        return;
    }
    Execute("PRAGMA journal_mode=WAL;");
    if (!initialized)
    {
        Transaction transaction(*this);
        // 并发首次建库时，等到写锁后可能已有完整结构。
        if (!CheckIdentity())
        {
            Execute(schema);
            Execute(("PRAGMA user_version=" + std::to_string(database_schema_version)).c_str());
            auto device = Prepare("INSERT INTO devices(id,active) VALUES(?,1)");
            device.Bind(1, NewId());
            device.Step();
        }
        transaction.Commit();
    }
    Check(sqlite3_db_config(db_.get(), SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 0, nullptr));
}

std::filesystem::path Database::File() const
{
    return FromUtf8(sqlite3_db_filename(db_.get(), "main"));
}

bool Database::CheckIdentity()
{
    auto info = Prepare("SELECT application_id,user_version,EXISTS(SELECT 1 FROM main.sqlite_schema) "
                        "FROM pragma_application_id, pragma_user_version");
    if (!info.Step())
    {
        throw Error(11, "INVALID_DATABASE", "无法读取数据库标识");
    }
    if (info.Number(0) == 0 && info.Number(1) == 0 && info.Number(2) == 0)
    {
        return false;
    }
    if (info.Number(0) != 0x41545249)
    {
        throw Error(11, "FOREIGN_DATABASE", "此数据库不属于 ATRIBOX");
    }
    // 开发期同一格式版本可能对应不同结构，版本相同仍需核对完整定义。
    if (info.Number(1) != database_schema_version || SchemaDigest(db_.get()) != CurrentSchemaDigest())
    {
        throw Error(11, "UNSUPPORTED_SCHEMA", "数据库格式或结构不匹配，请保留原库并使用新档案");
    }
    // 同步只在会话和快照中保留远端设备 ID。不能在身份不明确时任选一台设备的路径。
    if (!Prepare("SELECT 1 WHERE (SELECT count(*) FROM current_device)=1").Step())
    {
        throw Error(11, "INVALID_DATABASE", "档案必须有唯一的本机设备标识");
    }
    return true;
}

Statement Database::Prepare(const char* sql)
{
    return Statement(db_.get(), sql);
}

void Database::Execute(const char* sql)
{
    Check(sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr));
}

std::int64_t Database::Changes() const
{
    return sqlite3_total_changes64(db_.get());
}

void Database::Verify(bool full)
{
    auto check = Prepare(full ? "PRAGMA integrity_check" : "PRAGMA quick_check");
    if (!CheckIdentity() || !check.Step() || check.Text(0) != "ok" ||
        Prepare("PRAGMA foreign_key_check").Step())
    {
        throw Error(11, "INVALID_DATABASE", "数据库未通过完整性检查");
    }
}

void Database::BackupTo(const std::filesystem::path& destination)
{
    const auto target =
        Open(Utf8(destination), SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_NOFOLLOW);
    auto* raw = target.get();
    // 固定 WAL 读视图，分批复制期间其他连接仍可提交，持续写入也不会反复重启备份。
    Transaction view(*this, Access::Read);
    if (!CheckIdentity())
    {
        throw Error(11, "INVALID_DATABASE", "不能备份空数据库");
    }
    std::unique_ptr<sqlite3_backup, decltype(&sqlite3_backup_finish)> copy(
        sqlite3_backup_init(raw, "main", db_.get(), "main"), sqlite3_backup_finish);
    if (!copy)
    {
        Check(sqlite3_errcode(raw));
    }
    int step;
    do
    {
        step = sqlite3_backup_step(copy.get(), 256);
    } while (step == SQLITE_OK);
    if (step != SQLITE_DONE)
    {
        Check(step);
    }
    Check(sqlite3_backup_finish(copy.release()));
    view.Commit();
    // 备份必须能作为单个文件离线校验和携带。
    Check(sqlite3_exec(raw, "PRAGMA journal_mode=DELETE", nullptr, nullptr, nullptr));
}

Transaction::Transaction(Database& database, Access mode) : database_(database)
{
    database_.Execute(mode == Access::Read ? "BEGIN" : "BEGIN IMMEDIATE");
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
