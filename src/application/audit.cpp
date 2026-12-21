#include "application/automation_internal.hpp"
#include "application/store.hpp"
#include "core/content.hpp"
#include "sync/repository.hpp"

namespace atri::automation
{
Json Previous(Database& db, const Request& request)
{
    const auto& args = request.arguments;
    const auto id = args.at("id").get<std::string>();
    const auto game = storage::Find(db, id);
    Json before;
    before["id"] = game.id;
    before["revision"] = game.revision;
    if (request.operation == "game.update")
    {
        before["title"] = game.title;
        before["status"] = game.status;
    }
    else
    {
        before["field"] = args.at("field");
        auto row = db.Prepare("SELECT value,locked FROM metadata_fields "
                              "WHERE game_id=? AND field=? AND source='manual'");
        row.Bind(1, id);
        row.Bind(2, args.at("field").get<std::string>());
        if (row.Step())
        {
            before["value"] = row.Text(0);
            before["locked"] = row.Number(1);
        }
    }
    return before;
}

Json Undo(Database& db, const std::string& id)
{
    Transaction tx(db);
    auto row = db.Prepare("SELECT game_id,revision,previous FROM undo WHERE audit_id=?");
    row.Bind(1, id);
    if (!row.Step())
    {
        throw Error(3, "UNDO_NOT_FOUND", "该记录没有可撤销的修改");
    }
    const auto game = storage::Find(db, row.Text(0), row.Number(1));
    const auto before = Json::parse(row.Text(2));
    if (before.contains("field"))
    {
        auto clear =
            db.Prepare("DELETE FROM metadata_fields WHERE game_id=? AND field=? AND source='manual'");
        clear.Bind(1, game.id);
        clear.Bind(2, before.at("field").get<std::string>());
        clear.Step();
        if (before.contains("value"))
        {
            auto restore = db.Prepare("INSERT INTO metadata_fields(game_id,field,source,value,locked) "
                                      "VALUES(?,?,'manual',?,?)");
            restore.Bind(1, game.id);
            restore.Bind(2, before.at("field").get<std::string>());
            restore.Bind(3, before.at("value").get<std::string>());
            restore.Bind(4, before.at("locked").get<std::int64_t>());
            restore.Step();
        }
    }
    else
    {
        auto restore = db.Prepare("UPDATE games SET title=?,status=? WHERE id=?");
        restore.Bind(1, before.at("title").get<std::string>());
        restore.Bind(2, before.at("status").get<std::string>());
        restore.Bind(3, game.id);
        restore.Step();
    }
    storage::Touch(db, game.id);
    auto erase = db.Prepare("DELETE FROM undo WHERE audit_id=?");
    erase.Bind(1, id);
    erase.Step();
    tx.Commit();
    Json result;
    result["id"] = game.id;
    result["revision"] = game.revision + 1;
    return result;
}

void Audit(Database& db, const Identity& user, const Request& request, const std::string& outcome,
           const Json& result, const Json& previous)
{
    // 只记录固定字段名、内部 UUID 和结果码。撤销内容不进入审计或事件流。
    auto fields = Json::array();
    // clang-format off
    static constexpr const char* tracked[] =
    {
        "title", "status", "executable", "name", "note", "lock", "unlock", "value", "seconds",
        "file", "remote", "installation", "dry_run", "tag", "rating", "clear"
    };
    // clang-format on
    for (const auto key : tracked)
    {
        if (request.arguments.contains(key))
        {
            fields.push_back(key);
        }
    }
    std::string object;
    if (request.arguments.contains("id") && request.arguments.at("id").is_string())
    {
        object = request.arguments.at("id");
    }
    else if (result.is_object())
    {
        object = result.value("id", result.value("installation_id", ""));
    }
    if (!sync::Identifier(object))
    {
        object.clear();
    }
    auto row =
        db.Prepare("INSERT INTO audit(id,actor,source,request_id,task_id,operation,object_id,fields,outcome) "
                   "VALUES(?,?,?,?,?,?,?,?,?)");
    const auto id = NewId();
    row.Bind(1, id);
    row.Bind(2, user.actor);
    auto origin = db.Prepare("SELECT source FROM tasks WHERE id=?");
    origin.Bind(1, request.task);
    row.Bind(3, !request.task.empty() && origin.Step() ? origin.Text(0) : user.source);
    row.Bind(4, sync::Identifier(request.requestId) ? request.requestId : Digest(request.requestId));
    row.Bind(5, request.task);
    row.Bind(6, request.operation);
    row.Bind(7, object);
    row.Bind(8, fields.dump());
    row.Bind(9, outcome);
    row.Step();
    if (previous.is_object() && result.is_object() &&
        result.at("revision") == previous.at("revision").get<std::int64_t>() + 1)
    {
        auto undo = db.Prepare("INSERT INTO undo(audit_id,game_id,revision,previous) VALUES(?,?,?,?)");
        undo.Bind(1, id);
        undo.Bind(2, previous.at("id").get<std::string>());
        undo.Bind(3, result.at("revision").get<std::int64_t>());
        undo.Bind(4, previous.dump());
        undo.Step();
    }
    if (request.operation.starts_with("sync.") || request.operation.starts_with("metadata.") ||
        outcome == "REVISION_CONFLICT" || outcome == "PLAN_CHANGED")
    {
        auto event = db.Prepare("INSERT INTO events(kind,object_id,actor) VALUES(?,?,?)");
        event.Bind(1, outcome == "OK" ? request.operation : "operation." + outcome);
        event.Bind(2, object);
        event.Bind(3, user.actor);
        event.Step();
    }
}

Json History(Database& db, const Identity& user)
{
    auto rows = Json::array();
    auto query = db.Prepare(
        "SELECT a.id,created_at,actor,source,request_id,task_id,operation,object_id,"
        "fields,outcome,EXISTS(SELECT 1 FROM undo u JOIN games g ON g.id=u.game_id "
        "WHERE u.audit_id=a.id AND u.revision=g.revision AND g.deleted_at IS NULL) "
        "FROM audit a WHERE (?1='owner' OR actor=?1) AND object_id NOT IN private_ids ORDER BY rowid DESC");
    query.Bind(1, user.actor);
    while (query.Step())
    {
        Json row;
        int i = 0;
        for (const auto key :
             {"id", "created_at", "actor", "source", "request_id", "task_id", "operation", "object_id"})
        {
            row[key] = query.Text(i++);
        }
        row["fields"] = Json::parse(query.Text(8));
        row["outcome"] = query.Text(9);
        row["undo_available"] = query.Number(10) != 0;
        rows.push_back(std::move(row));
    }
    return rows;
}

Json Events(const Library& library, const Identity& user, std::int64_t after, const std::string& kind)
{
    auto rows = Json::array();
    if (!std::filesystem::exists(library.File()))
    {
        return rows;
    }
    auto db = storage::OpenLibrary(library.File(), Access::Read);
    auto events = db.Prepare("SELECT sequence,created_at,kind,object_id FROM events WHERE sequence>?1 AND "
                             "game_id NOT IN private_ids AND object_id NOT IN private_ids "
                             "AND (?2='' OR kind=?2) AND (?3='owner' OR actor=?3 OR "
                             "(actor='' AND game_id<>'' AND (?4='' OR game_id=?4))) "
                             "ORDER BY sequence LIMIT 500");
    events.Bind(1, after);
    events.Bind(2, kind);
    events.Bind(3, user.actor);
    events.Bind(4, user.scope.value("game", ""));
    while (events.Step())
    {
        Json item;
        item["sequence"] = events.Number(0);
        item["created_at"] = events.Text(1);
        item["kind"] = events.Text(2);
        item["object_id"] = events.Text(3);
        rows.push_back(std::move(item));
    }
    return rows;
}
} // namespace atri::automation
