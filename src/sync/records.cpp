#include "sync/records.hpp"
#include "sync/cipher.hpp"
#include "sync/identity.hpp"

#include "core/content.hpp"
#include "core/formats.hpp"
#include "core/playtime.hpp"
#include "core/result.hpp"

#include <algorithm>
#include <sstream>

namespace atri::sync
{
bool Timestamp(const std::string& text)
{
    constexpr std::string_view shape = "0000-00-00T00:00:00.000Z";
    if (text.size() != shape.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < shape.size(); ++i)
    {
        if (shape[i] == '0' ? text[i] < '0' || text[i] > '9' : text[i] != shape[i])
        {
            return false;
        }
    }
    return true;
}

namespace
{
std::string SessionPath(const Cipher& cipher, const std::string& repository, const Json& row)
{
    const auto month =
        row.at("device_id").get<std::string>() + "/" + row.at("started_at").get<std::string>().substr(0, 7);
    if (!cipher.Enabled("sessions"))
    {
        return "sessions/" + month + ".jsonl";
    }
    // 仍按设备和月份增量写入，避免在路径上直接暴露设备和游玩月份。
    return "sessions/" + cipher.Identity("git/" + repository + "/sessions/" + month) + ".bin";
}

Json Header(const Main& main, const Cipher& cipher, const std::string& modules)
{
    auto identity = main.header;
    identity["format"] = "atribox/git";
    identity["protocol_version"] = sync_protocol_version;
    identity["repository_id"] = main.repository;
    // 尚未发布的模块不预设加密策略。另一个模块的密钥指纹必须原样保留。
    for (const std::string domain : {"saves", "sessions"})
    {
        const auto flag = domain + "_initialized";
        if (modules != "both" && modules != domain)
        {
            identity[flag] = identity.value(flag, false);
            continue;
        }
        identity[flag] = true;
        if (cipher.Enabled(domain))
        {
            identity[domain + "_key"] =
                cipher.Identity("git/" + main.repository + (domain == "saves" ? "" : "/sessions"));
        }
    }
    return identity;
}

} // namespace

void ValidateSession(const Json& record)
{
    Require(record.size() == (record.contains("pauses") ? 8 : 7) && Identifier(record.at("id")) &&
            Identifier(record.at("device_id")) && Identifier(record.at("edition_id")) &&
            Timestamp(record.at("started_at")) && Timestamp(record.at("checked_at")));
    const auto& versions = record.at("versions");
    Require(versions.is_array() && !versions.empty() && record.at("revision") == versions.size());
    for (const auto& version : versions)
    {
        const auto& state = version.at("state");
        const auto& duration = version.at("elapsed_ms");
        Require(duration.is_number_integer() && duration.get<std::int64_t>() >= 0);
        if (state == "deleted")
        {
            Require(version.size() == 3 && &version == &versions.back() &&
                    Identifier(version.at("deleted_by")));
        }
        else
        {
            Require(version.size() == 2 && (state == "completed" || state == "interrupted"));
        }
    }
    if (record.contains("pauses"))
    {
        const auto& pauses = record.at("pauses");
        Require(!pauses.empty() && ValidPauses(pauses, versions.front().at("elapsed_ms")));
    }
}

bool MergeDeletion(Json& deleted, const std::string& id, const Json& marker)
{
    const auto& revision = marker.at("revision");
    const auto& parent = marker.at("parent_id");
    Require(Identifier(id) && marker.size() == 4 && Identifier(marker.at("edition_id")) &&
            Identifier(marker.at("deleted_by")) && (parent == "" || (parent != id && Identifier(parent))) &&
            revision.is_number_integer() && revision.get<std::int64_t>() > 1);
    if (deleted.contains(id))
    {
        const auto& old = deleted.at(id);
        Require(old.at("edition_id") == marker.at("edition_id") && old.at("parent_id") == parent);
        if (old.at("revision") > revision ||
            (old.at("revision") == revision && old.at("deleted_by") >= marker.at("deleted_by")))
        {
            return false;
        }
    }
    deleted[id] = marker;
    return true;
}

namespace
{
Json Version(Statement& row, int column)
{
    Json value;
    value["state"] = row.Text(column);
    value["elapsed_ms"] = row.Number(column + 1);
    return value;
}
} // namespace

Main ReadMain(const Repository& git, const Index& refs, const Cipher& cipher, const std::string& modules)
{
    Main main;
    if (!refs.contains(mainRef))
    {
        return main;
    }
    main.root = git.Root(refs.at(mainRef), false);
    auto files = git.Files(main.root);
    if (!files.contains("atribox.json"))
    {
        throw Error(7, "FOREIGN_REPOSITORY", "目标缺少 ATRIBOX 数据标识，拒绝接管现有仓库");
    }
    const auto identity = Json::parse(git.Read(files.at("atribox.json")));
    Require(identity.at("format") == "atribox/git" && Identifier(identity.at("repository_id")));
    CheckProtocol(identity);
    main.repository = identity.at("repository_id");
    const auto expected = Header(main, cipher, modules);
    Require(identity.size() == 5 + identity.count("saves_key") + identity.count("sessions_key"));
    for (const std::string domain : {"saves", "sessions"})
    {
        const auto key = domain + "_key";
        const auto initialized = identity.at(domain + "_initialized").get<bool>();
        Require(!identity.contains(key) || (initialized && ValidDigest(identity.at(key))));
        if (initialized && (modules == "both" || modules == domain) &&
            (identity.contains(key) != expected.contains(key) ||
             (expected.contains(key) && expected.at(key) != identity.at(key))))
        {
            throw UnlockError(11, "AUTHENTICATION_FAILED", "Git 目标的加密范围或密钥不匹配。");
        }
    }
    main.header = identity;
    main.original["atribox.json"] = identity.dump();
    files.erase("atribox.json");
    std::erase_if(files,
                  [&](const auto& item)
                  {
                      if (item.first.starts_with("sessions/"))
                      {
                          Require(identity.at("sessions_initialized") == true);
                          return modules == "saves";
                      }
                      return modules == "sessions" && item.first.starts_with("deletions/");
                  });
    main.original.merge(git.ReadBlobs(files));
    for (const auto& [path, bytes] : main.original)
    {
        if (path.starts_with("games/"))
        {
            const auto document = Json::parse(bytes);
            Require(IdentityPath(document) == path);
            AddIdentity(main, document);
        }
        else if (path.starts_with("deletions/"))
        {
            // 单标签取回也读取 main，分步发布留下的旧标签不能绕过删除。
            const auto id = path.substr(std::string_view("deletions/").size(), 36);
            Require(path == "deletions/" + id + ".json" &&
                    MergeDeletion(main.deleted, id, Json::parse(bytes)));
        }
        else if (path.starts_with("merges/"))
        {
            auto row = Json::parse(bytes);
            const auto id = row.at("merge_id").get<std::string>();
            Require(Identifier(id) && path == "merges/" + id + ".json" &&
                    main.merges.emplace(id, std::move(row)).second);
        }
        else
        {
            Require(path == "atribox.json" ||
                    (path.starts_with("sessions/") &&
                     path.ends_with(cipher.Enabled("sessions") ? ".bin" : ".jsonl")));
        }
    }
    ValidateIdentities(main);
    for (const auto& [id, marker] : main.deleted.items())
    {
        Require(main.editions.contains(marker.at("edition_id").get<std::string>()));
    }
    ResolveMerges(main);
    for (auto& [path, bytes] : main.original)
    {
        if (!path.starts_with("sessions/"))
        {
            continue;
        }
        if (cipher.Enabled("sessions"))
        {
            // 保留认证后的原文用于变化比较。无变化的月份沿用原树中的密文。
            bytes = cipher.Decode("sessions", "git/" + main.repository + "/" + path, bytes);
        }
        Require(!bytes.empty());
        std::istringstream lines(bytes);
        for (std::string line; std::getline(lines, line);)
        {
            auto row = Json::parse(line);
            ValidateSession(row);
            Require(SessionPath(cipher, main.repository, row) == path &&
                    main.editions.contains(row.at("edition_id").get<std::string>()));
            const auto id = row.at("id").get<std::string>();
            Require(main.sessions.emplace(id, std::move(row)).second);
        }
    }
    return main;
}

void WriteMain(const Repository& git, const Index& refs, const Main& main, const Cipher& cipher,
               Index& changes, const std::string& modules)
{
    Index edits;
    auto put = [&](const std::string& path, const std::string& bytes)
    {
        if (!main.original.contains(path) || main.original.at(path) != bytes)
        {
            if (path.starts_with("sessions/") && cipher.Enabled("sessions"))
            {
                edits[path] = cipher.Encode("sessions", "git/" + main.repository + "/" + path, bytes);
            }
            else
            {
                edits[path] = bytes;
            }
        }
    };
    put("atribox.json", Header(main, cipher, modules).dump());
    const auto write = [&](const Records& documents)
    {
        for (const auto& [id, document] : documents)
        {
            put(IdentityPath(document), document.dump());
        }
    };
    write(main.identities);
    write(main.releases);
    for (const auto& [id, marker] : main.deleted.items())
    {
        put("deletions/" + id + ".json", marker.dump());
    }
    for (const auto& [id, event] : main.merges)
    {
        put("merges/" + id + ".json", event.dump());
    }
    Index months;
    for (const auto& [id, row] : main.sessions)
    {
        months[SessionPath(cipher, main.repository, row)] += row.dump() + "\n";
    }
    for (const auto& [name, bytes] : months)
    {
        put(name, bytes);
    }
    if (!edits.empty())
    {
        changes[mainRef] = git.CommitFiles(edits, Lookup(refs, mainRef));
    }
}

bool CanForward(const Json& target, const Mapping& mapping, const std::string& source, const char* type)
{
    // 本机新建和原路回传只需要当前目标的上传授权。解绑后保留来源 ID，不能变成本机记录。
    if (source.empty() || target.at("id") == source)
    {
        return true;
    }
    const auto& sources = target.at("sources");
    if (!sources.contains(mapping.edition))
    {
        return false;
    }
    const auto scope = sources.at(mapping.edition).value(source, "");
    return scope == "both" || scope == type;
}

Records LocalSessions(Database& db, const Mapping& mapping, const Json* destination)
{
    // 运行中会话的最后计时点仍在变化，只发布已封口的记录。
    auto rows = db.Prepare(
        "SELECT id,device_id,started_at,checked_at,revision,state,elapsed_ms,deleted_by,source_remote,pauses "
        "FROM sessions WHERE edition_id=? AND state<>'running' AND (state<>'deleted' OR deleted_by IS NOT "
        "NULL)");
    rows.Bind(1, mapping.edition);
    Records result;
    while (rows.Step())
    {
        if (destination && !CanForward(*destination, mapping, rows.Text(8), "sessions"))
        {
            continue;
        }
        auto& row = result[rows.Text(0)];
        row["id"] = rows.Text(0);
        row["device_id"] = rows.Text(1);
        row["edition_id"] = mapping.remoteEdition;
        row["started_at"] = rows.Text(2);
        row["checked_at"] = rows.Text(3);
        row["revision"] = rows.Number(4);
        if (rows.Text(9) != "[]")
        {
            row["pauses"] = Json::parse(rows.Text(9));
        }
        auto history =
            db.Prepare("SELECT state,elapsed_ms FROM session_edits WHERE session_id=? ORDER BY revision");
        history.Bind(1, rows.Text(0));
        auto& versions = row["versions"] = Json::array();
        while (history.Step())
        {
            versions.push_back(Version(history, 0));
        }
        versions.push_back(Version(rows, 5));
        if (!rows.Text(7).empty())
        {
            versions.back()["deleted_by"] = rows.Text(7);
        }
        ValidateSession(row);
    }
    return result;
}

void MergeSessions(Records& into, const Records& from, Records* changes)
{
    for (const auto& [id, row] : from)
    {
        auto [found, inserted] = into.emplace(id, row);
        if (inserted)
        {
            if (changes)
            {
                changes->emplace(id, row);
            }
            continue;
        }
        if (found->second == row)
        {
            continue;
        }
        auto& old = found->second;
        const auto& a = old.at("versions");
        const auto& b = row.at("versions");
        // 两台设备删除同一修订时按来源稳定收敛。时长分歧仍交给用户处理。
        const bool sameDelete = a.size() == b.size() && a.back().at("state") == "deleted" &&
                                b.back().at("state") == "deleted" &&
                                a.back().at("elapsed_ms") == b.back().at("elapsed_ms");
        const auto shared = std::min(a.size(), b.size()) - (sameDelete ? 1 : 0);
        if (old.at("edition_id") != row.at("edition_id") || old.at("device_id") != row.at("device_id") ||
            old.at("started_at") != row.at("started_at") || old.at("checked_at") != row.at("checked_at") ||
            old.contains("pauses") != row.contains("pauses") ||
            (old.contains("pauses") && old.at("pauses") != row.at("pauses")) ||
            !std::equal(a.begin(), a.begin() + shared, b.begin()))
        {
            throw Error(7, "SESSION_CONFLICT", "同一会话存在不兼容的修订，保留双方记录");
        }
        if (b.size() > a.size() || (sameDelete && b.back().at("deleted_by") > a.back().at("deleted_by")))
        {
            old = row;
            if (changes)
            {
                changes->emplace(id, row);
            }
        }
    }
}

void SaveSessions(Database& db, const Mapping& mapping, const Records& records, const std::string& source)
{
    // 写回前必须合并全部本机修订，包括不允许向当前目标转发的记录。
    auto current = LocalSessions(db, mapping, nullptr);
    Records merged = records;
    MergeSessions(merged, current);
    for (const auto& [id, row] : merged)
    {
        if (row.at("edition_id") != mapping.remoteEdition || (current.contains(id) && current.at(id) == row))
        {
            continue;
        }
        const auto& versions = row.at("versions");
        const auto& last = versions.back();
        // 本机移除不写远端标记，也不能被其他设备仍在使用的同一会话重新导入。
        if (!current.contains(id))
        {
            auto hidden = db.Prepare("SELECT 1 FROM sessions WHERE id=? AND edition_id=? "
                                     "AND state='deleted' AND deleted_by IS NULL");
            hidden.Bind(1, id);
            hidden.Bind(2, mapping.edition);
            if (hidden.Step())
            {
                continue;
            }
        }
        auto save = db.Prepare(R"sql(
            INSERT INTO sessions(id,edition_id,device_id,started_at,checked_at,revision,state,elapsed_ms,deleted_by,source_remote,pauses)
            VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?9,?10,?11)
            ON CONFLICT(id) DO UPDATE SET revision=excluded.revision, state=excluded.state,
                elapsed_ms=excluded.elapsed_ms, deleted_by=excluded.deleted_by, source_remote=excluded.source_remote
            WHERE sessions.edition_id=excluded.edition_id AND (
                (sessions.revision<excluded.revision AND sessions.state NOT IN ('running','deleted')) OR
                (sessions.revision=excluded.revision AND sessions.state='deleted' AND excluded.state='deleted'))
        )sql");
        save.Bind(1, id);
        save.Bind(2, mapping.edition);
        save.Bind(3, row.at("device_id").get<std::string>());
        save.Bind(4, row.at("started_at").get<std::string>());
        save.Bind(5, row.at("checked_at").get<std::string>());
        save.Bind(6, row.at("revision").get<std::int64_t>());
        save.Bind(7, last.at("state").get<std::string>());
        save.Bind(8, last.at("elapsed_ms").get<std::int64_t>());
        if (last.at("state") == "deleted")
        {
            save.Bind(9, last.at("deleted_by").get<std::string>());
        }
        save.Bind(10, source);
        save.Bind(11, row.contains("pauses") ? row.at("pauses").dump() : "[]");
        const auto before = db.Changes();
        save.Step();
        Require(db.Changes() == before + 1);
        for (std::size_t i = 0; i + 1 < versions.size(); ++i)
        {
            auto edit = db.Prepare("INSERT INTO session_edits(session_id,revision,state,elapsed_ms) "
                                   "VALUES(?,?,?,?) ON CONFLICT DO NOTHING");
            edit.Bind(1, id);
            edit.Bind(2, static_cast<std::int64_t>(i + 1));
            edit.Bind(3, versions.at(i).at("state").get<std::string>());
            edit.Bind(4, versions.at(i).at("elapsed_ms").get<std::int64_t>());
            edit.Step();
        }
    }
}
} // namespace atri::sync
