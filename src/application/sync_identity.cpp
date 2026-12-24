#include "application/sync_internal.hpp"
#include "sync/identity.hpp"

#include <algorithm>
#include <optional>
#include <set>
#include <sstream>

namespace atri::sync
{
namespace
{
Json Labels(const std::string& text)
{
    std::istringstream lines(text);
    std::set<std::string> values;
    for (std::string line; values.size() < 128 && std::getline(lines, line);)
    {
        if (line.find_first_not_of(" \t\r") != line.npos)
        {
            values.insert(storage::RequireText(line));
        }
    }
    return values;
}

Json Work(Database& db, const save::Scope& scope)
{
    const auto game = storage::Find(db, scope.game, scope.gameRevision);
    auto metadata = storage::ReadMetadata(db, game, ReadSourceOrder(db.File()));
    Json value;
    value["schema_version"] = 1;
    value["game_id"] = game.id;
    value["title"] = game.title;
    value["created_at"] = game.created_at;
    value["original_title"] = metadata.fields["original"].value;
    value["release_date"] = metadata.fields["released"].value;
    value["developer"] = Labels(metadata.fields["developer"].value);
    value["aliases"] = Labels(metadata.fields["aliases"].value + "\n" + metadata.fields["name_cn"].value +
                              "\n" + metadata.fields["english"].value);
    auto& ids = value["external_ids"] = Json::object();
    if (!scope.steam.empty())
    {
        const auto [it, added] = metadata.external_ids.emplace("steam", scope.steam);
        if (!added && it->second != scope.steam)
        {
            throw Error(7, "IDENTITY_CONFLICT", "安装实例与作品资料的 Steam AppID 不一致");
        }
    }
    for (const auto& [source, id] : metadata.external_ids)
    {
        ids[source == "nextmoe" ? "kungal" : source].push_back(id);
    }
    return value;
}

Json Release(Database& db, const save::Scope& scope, const Mapping& mapping)
{
    auto row = db.Prepare("SELECT name FROM editions WHERE id=? AND game_id=?");
    row.Bind(1, scope.edition);
    row.Bind(2, scope.game);
    Require(row.Step());
    Json release;
    release["schema_version"] = 1;
    release["edition_id"] = mapping.remoteEdition;
    release["game_id"] = mapping.remoteGame;
    release["save_compatibility_id"] = mapping.remoteEdition;
    release["name"] = row.Text(0);
    release["external_ids"] = Json::object();
    if (!scope.steam.empty())
    {
        release["external_ids"]["steam_appid"] = scope.steam;
    }
    auto& fingerprints = release["fingerprints"] = Json::array();
    if (scope.executable.empty())
    {
        return release;
    }
    // 摘要只用于提示。程序缺失或不可读时仍允许备份，绝不向远端写入路径或文件名。
    try
    {
        CheckPath(scope.executable);
        if (std::filesystem::is_regular_file(scope.executable) &&
            std::filesystem::file_size(scope.executable) <= 128 * 1024 * 1024)
        {
            const auto content = HashFile(scope.executable);
            Json fp;
            fp["algorithm"] = "blake3";
            fp["size"] = content.size;
            fp["digest"] = content.digest;
            fingerprints.push_back(std::move(fp));
        }
    }
    catch (const Error&)
    {
    }
    catch (const std::filesystem::filesystem_error&)
    {
    }
    return release;
}

std::set<std::u32string> Titles(const Json& game)
{
    std::set<std::u32string> keys;
    const auto add = [&](const Json& title)
    {
        const auto key = storage::TitleKey(title.get_ref<const std::string&>());
        if (!key.empty())
        {
            keys.insert(key);
        }
    };
    add(game.at("title"));
    add(game.at("original_title"));
    for (const auto& alias : game.at("aliases"))
    {
        add(alias);
    }
    return keys;
}

Json Candidates(Database& db, const Main& main, const Json& work, const Json& release)
{
    const auto titles = Titles(work);
    std::set<std::string> sameProgram;
    for (const auto& [edition, row] : main.releases)
    {
        const auto& hashes = row.at("fingerprints");
        if (!release.at("fingerprints").empty() &&
            std::find(hashes.begin(), hashes.end(), release.at("fingerprints").front()) != hashes.end())
        {
            sameProgram.insert(main.editions.at(edition));
        }
    }
    auto list = Json::array();
    for (const auto& [id, remote] : main.identities)
    {
        const auto names = Titles(remote);
        const bool exact = std::ranges::any_of(names,
                                               [&](const auto& key)
                                               {
                                                   return titles.contains(key);
                                               });
        const bool partial =
            !exact && std::ranges::any_of(names,
                                          [&](const auto& name)
                                          {
                                              return std::ranges::any_of(
                                                  titles,
                                                  [&](const auto& key)
                                                  {
                                                      return std::min(key.size(), name.size()) >= 3 &&
                                                             (name.find(key) != name.npos ||
                                                              key.find(name) != key.npos);
                                                  });
                                          });
        if ((!exact && !partial) || storage::ContainsPrivateData(db, id))
        {
            continue;
        }
        const bool metadata =
            work.at("original_title") != "" && work.at("original_title") == remote.at("original_title") &&
            !work.at("developer").empty() && work.at("developer") == remote.at("developer") &&
            work.at("release_date") != "" && work.at("release_date") == remote.at("release_date");
        Json candidate;
        candidate["game_id"] = id;
        candidate["title"] = remote.at("title");
        candidate["reason"] = partial                    ? "similar_title"
                              : sameProgram.contains(id) ? "title_and_executable"
                              : metadata                 ? "metadata"
                                                         : "title";
        list.push_back(std::move(candidate));
    }
    return list;
}

[[noreturn]] void Conflict()
{
    throw Error(7, "IDENTITY_CONFLICT", "已有绑定、作品 UUID 或外部 ID 指向不同作品，请先核对关联");
}
} // namespace

IdentityIndex::IdentityIndex(Database& db, const Json& target, const Main& main)
{
    // 索引只在本次获取的远端状态内有效，并发重试必须连同映射一起重建。
    auto rows =
        db.Prepare("SELECT b.remote_game,b.remote_edition,e.game_id,b.edition_id FROM sync_bindings b "
                   "JOIN editions e ON b.edition_id=e.id WHERE b.remote_id=?");
    rows.Bind(1, target.at("id").get<std::string>());
    while (rows.Step())
    {
        const auto owner = rows.Text(0), edition = rows.Text(1), game = rows.Text(2);
        bound[edition] = rows.Text(3);
        links[game][edition] = owner;
        const auto [it, added] = owners.emplace(owner, game);
        if (!added && it->second != game)
        {
            it->second.clear();
        }
    }
    for (const auto& [game, identity] : main.identities)
    {
        for (const auto& [source, values] : identity.at("external_ids").items())
        {
            external[std::make_pair(source, values.front().get<std::string>())].insert(game);
        }
    }
}

bool Match(Database& db, const Json& target, Mapping& mapping, Main& main, const save::Scope& scope,
           const SyncRequest& request, bool upload, Json& result, Main* staged, const IdentityIndex* index)
{
    auto work = Work(db, scope);
    if (!request.remoteGame.empty() && request.remoteGame != "new" && !Identifier(request.remoteGame))
    {
        throw Error(2, "INVALID_IDENTIFIER", "请使用远端作品的完整 UUID 或 new");
    }
    std::string selected, reason;
    const auto select = [&](const std::string& id, const std::string& by)
    {
        if (!selected.empty() && selected != id)
        {
            Conflict();
        }
        if (selected.empty())
        {
            selected = id;
            reason = by;
        }
    };
    std::optional<IdentityIndex> localIndex;
    if (!index)
    {
        index = &localIndex.emplace(db, target, main);
    }
    // 标准存储的每类清单独立携带身份。核对过根标识及历史批次后，首次发布其他模块时
    // 可沿用本机已确认的绑定，任何已读到的版本归属仍必须一致。
    const bool partial = (staged || request.progress || !request.tag.empty()) && target.at("kind") != "git" &&
                         target.at("repository_id") != "";
    if (const auto links = index->links.find(scope.game); links != index->links.end())
    {
        for (const auto& [remoteEdition, owner] : links->second)
        {
            if ((!partial || main.editions.contains(remoteEdition)) &&
                Lookup(main.editions, remoteEdition) != owner)
            {
                throw Error(7, "BINDING_CONFLICT", "已绑定的远端版本丢失或归属改变");
            }
            select(owner, "binding");
        }
    }
    if (main.identities.contains(scope.game))
    {
        select(scope.game, "uuid");
    }
    const auto& edition = mapping.remoteEdition;
    const bool exists = main.editions.contains(edition);
    if (exists)
    {
        select(main.editions.at(edition), edition == scope.edition ? "uuid" : "confirmed_edition");
    }
    else if (!(partial && target.at("bindings").contains(scope.edition)) &&
             (edition != scope.edition || target.at("bindings").contains(scope.edition)))
    {
        throw Error(3, "REMOTE_EDITION_NOT_FOUND", "找不到指定的远端版本，请先检查目标");
    }
    if (!request.remoteGame.empty() && request.remoteGame != "new")
    {
        if (!main.identities.contains(request.remoteGame))
        {
            throw Error(3, "REMOTE_GAME_NOT_FOUND", "找不到指定的远端作品");
        }
        select(request.remoteGame, "confirmed_game");
    }
    for (const auto& [source, values] : work.at("external_ids").items())
    {
        const auto match = index->external.find(std::make_pair(source, values.front().get<std::string>()));
        if (match != index->external.end())
        {
            for (const auto& id : match->second)
            {
                select(id, "external_id");
            }
        }
    }
    if ((!selected.empty() && storage::ContainsPrivateData(db, selected) && !request.privateRevision) ||
        (index->owners.contains(selected) && index->owners.at(selected) != scope.game) ||
        (!selected.empty() && request.remoteGame == "new" && selected != scope.game))
    {
        Conflict();
    }
    mapping.remoteGame = selected.empty() ? scope.game : selected;
    work["game_id"] = mapping.remoteGame;
    auto release = Release(db, scope, mapping);
    if (selected.empty() && request.remoteGame.empty())
    {
        result["candidates"] = Candidates(db, main, work, release);
        if (!result.at("candidates").empty() && (!request.preview || staged) && !request.pushGame && upload)
        {
            throw Error(6, "IDENTITY_CONFIRMATION_REQUIRED",
                        "发现相似作品，请预览后指定 --remote-game 作品 ID 或 new");
        }
    }
    // 仅下载的目标可以取回同一作品的会话，不能把本机版本绑定到任一看似兼容的存档。
    const bool sessionsOnly = staged && request.edition.empty() && request.installation.empty() && !exists &&
                              !upload && !selected.empty() && request.tag.empty() &&
                              request.modules != "saves" &&
                              target.at("options").value("scope", "both") != "saves";
    if (!exists && !upload && !sessionsOnly)
    {
        throw Error(3, "REMOTE_EDITION_NOT_FOUND", "该版本尚未关联，请先检查目标并选择兼容版本");
    }
    const auto old = main.identities.contains(selected) ? main.identities.at(selected) : Json();
    const auto previous = exists ? main.releases.at(edition) : Json();
    // 批量匹配先在作品级副本上校验，所有版本通过后再并入同一份远端索引。
    auto& out = staged ? *staged : main;
    if (staged && !old.is_null())
    {
        AddIdentity(out, old);
        if (exists)
        {
            AddIdentity(out, previous);
        }
    }
    AddIdentity(out, work);
    if (!sessionsOnly)
    {
        AddIdentity(out, release);
    }
    if (!staged)
    {
        ValidateIdentities(out);
    }
    result["remote_game"] = mapping.remoteGame;
    result["remote_title"] = out.identities.at(mapping.remoteGame).at("title");
    result["identity_match"] = selected.empty() ? "new" : reason;
    return upload && (old != out.identities.at(mapping.remoteGame) || previous != out.releases.at(edition));
}

void ImportSessions(Database& db, const Json& target, const Editions& editions, const Main& main)
{
    Require(!editions.empty());
    SessionIndex records;
    for (const auto& [id, row] : main.sessions)
    {
        records[row.at("edition_id").get<std::string>()].emplace(id, row);
    }
    ImportSessions(db, target, editions, main, records);
}

void ImportSessions(Database& db, const Json& target, const Editions& editions, const Main& main,
                    SessionIndex& records)
{
    bool added = false;
    for (const auto& mapping : editions)
    {
        auto exists = db.Prepare("SELECT game_id FROM editions WHERE id=?");
        exists.Bind(1, mapping.edition);
        if (!exists.Step())
        {
            // 只登记版本，不伪造安装实例，也不复制它的快照、规则或启动参数。
            const auto base = main.releases.at(mapping.remoteEdition).at("name").get<std::string>();
            auto name = base;
            auto duplicate = db.Prepare("SELECT 1 FROM editions WHERE game_id=? AND name=?");
            for (int suffix = 2;; ++suffix)
            {
                duplicate.Bind(1, mapping.game);
                duplicate.Bind(2, name);
                if (!duplicate.Step())
                {
                    break;
                }
                duplicate.Reset();
                name = base + " (" + std::to_string(suffix) + ")";
            }
            auto add = db.Prepare("INSERT INTO editions(id,game_id,name) VALUES(?,?,?)");
            add.Bind(1, mapping.edition);
            add.Bind(2, mapping.game);
            add.Bind(3, name);
            add.Step();
            added = true;
        }
        else if (exists.Text(0) != mapping.game)
        {
            Conflict();
        }
        Pin(db, target, mapping, main);
        SaveSessions(db, mapping, records[mapping.remoteEdition], target.at("id"));
    }
    if (added)
    {
        storage::Touch(db, editions.front().game);
    }
}

Fields RemoteSources(Database& db, const std::string& game, const Json& work)
{
    Fields sources;
    for (const auto& [provider, values] : work.at("external_ids").items())
    {
        const std::string source = provider == "kungal" ? "nextmoe" : provider;
        const auto external = values.front().get<std::string>();
        auto used = db.Prepare(
            "SELECT 1 FROM external_ids WHERE source=?1 AND external_id=?2 AND game_id<>?3 "
            "UNION ALL SELECT 1 FROM steam_apps s JOIN installations i ON i.id=s.installation_id "
            "JOIN editions e ON e.id=i.edition_id WHERE ?1='steam' AND s.app_id=?2 AND e.game_id<>?3");
        used.Bind(1, source);
        used.Bind(2, external);
        used.Bind(3, game);
        if (used.Step())
        {
            Conflict();
        }
        sources.emplace(source, external);
    }
    return sources;
}

bool StoreSources(Database& db, const std::string& game, const Fields& sources)
{
    const auto before = db.Changes();
    for (const auto& [source, external] : sources)
    {
        storage::StoreSubject(db, game, Subject(source, external));
    }
    return db.Changes() != before;
}

Fields ImportIdentity(Database& db, const Json& target, const Json& work, bool preview)
{
    const auto id = work.at("game_id").get<std::string>();
    // 从远端新建档案条目时复用原始 UUID。已存在的作品走常规同步，避免重复导入。
    auto existing = db.Prepare("SELECT 1 FROM games WHERE id=?1 UNION ALL "
                               "SELECT 1 FROM sync_bindings WHERE remote_game=?1 AND remote_id=?2");
    existing.Bind(1, id);
    existing.Bind(2, target.at("id").get<std::string>());
    if (existing.Step())
    {
        Conflict();
    }
    const auto sources = RemoteSources(db, id, work);
    if (preview)
    {
        return sources;
    }
    auto add = db.Prepare("INSERT INTO games(id,title,created_at) VALUES(?,?,?)");
    add.Bind(1, id);
    add.Bind(2, work.at("title").get<std::string>());
    add.Bind(3, work.at("created_at").get<std::string>());
    add.Step();
    StoreSources(db, id, sources);
    return sources;
}

Json ImportWork(Database& db, const Json& target, const Main& main, const SyncRequest& request)
{
    const auto& id = request.remoteGame;
    if (!main.identities.contains(id))
    {
        throw Error(3, "REMOTE_GAME_NOT_FOUND", "找不到要导入的远端作品");
    }
    const auto& work = main.identities.at(id);
    Json state;
    state["repository"] = main.repository;
    state["target"] = target.at("id");
    state["policy"] = target.at("policy_state");
    state["identity"] = work;
    Editions editions;
    for (const auto& [edition, owner] : main.editions)
    {
        if (owner == id)
        {
            state["releases"][edition] = main.releases.at(edition);
            editions.emplace_back(id, edition, id, edition);
        }
    }
    for (const auto& [key, row] : main.sessions)
    {
        if (main.editions.at(row.at("edition_id").get<std::string>()) == id)
        {
            state["sessions"][key] = row;
        }
    }
    const auto document = state.dump();
    const auto digest = Digest(document);
    if (!request.expectedState.empty() && request.expectedState != digest)
    {
        throw Error(7, "PLAN_CHANGED", "待导入作品已变化，请重新预览");
    }
    Transaction tx(db, request.preview ? Access::Read : Access::Write);
    if (storage::ContainsPrivateData(db, document))
    {
        throw Error(5, "PERMISSION_DENIED", "无法导入隐藏作品");
    }
    const auto sources = ImportIdentity(db, target, work, request.preview);
    Json result;
    result["game_id"] = id;
    result["title"] = work.at("title");
    result["external_ids"] = work.at("external_ids");
    result["editions"] = editions.size();
    result["dry_run"] = request.preview;
    SessionSummary(main, editions.front(), result, true);
    if (request.preview)
    {
        result["sync_state"] = digest;
        for (const auto& [site, external] : sources)
        {
            result["metadata_sources"].push_back(site);
        }
        return result;
    }
    ImportSessions(db, target, editions, main);
    tx.Commit();
    QueueMetadata(db, target.at("id"), id, sources);
    return result;
}

void SessionSummary(const Main& main, const Mapping& mapping, Json& result, bool include)
{
    result["sessions"] = 0;
    if (include)
    {
        result["sessions"] = std::count_if(
            main.sessions.begin(), main.sessions.end(),
            [&](const auto& entry)
            {
                return main.editions.at(entry.second.at("edition_id").template get<std::string>()) ==
                       mapping.remoteGame;
            });
    }
}
} // namespace atri::sync
