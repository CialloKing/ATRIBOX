#include "application/automation_internal.hpp"
#include "application/sync_selection.hpp"
#include "sync/catalog.hpp"
#include "sync/identity.hpp"
#include <algorithm>
#include <optional>

namespace atri::sync
{
namespace
{
namespace fs = std::filesystem;
std::string Modules(bool sessions, bool saves)
{
    return sessions && saves ? "both" : sessions ? "sessions" : "saves";
}

bool Conflict(const Error& error)
{
    return error.code == "IDENTITY_CONFLICT" || error.code == "IDENTITY_CONFIRMATION_REQUIRED" ||
           error.code == "BINDING_CONFLICT" || error.code == "REMOTE_EDITION_NOT_FOUND";
}

using WorkSources = std::map<std::string, Fields>;

WorkSources MatchWorks(Database& db, const Json& target, const SyncRequest& request, SelectionList& items,
                       Main& main, bool discover, Json& result)
{
    WorkSources incoming;
    // 每部作品的全部版本一起核对。失败时丢弃暂存身份，不能留下半个作品或覆盖其他作品的版本。
    std::map<std::string, std::vector<Selection*>> groups;
    for (auto& item : items)
    {
        groups[item.scope.game].push_back(&item);
    }
    const IdentityIndex index(db, target, main);
    const auto checkSources = [&](const Json& work)
    {
        for (const auto& [source, values] : work.at("external_ids").items())
        {
            if (index.external.at(std::make_pair(source, values.front().get<std::string>())).size() > 1)
            {
                throw Error(7, "IDENTITY_CONFLICT", "多部远端作品共用同一外部 ID");
            }
        }
    };
    Index owners, versions;
    Names blocked;
    Main accepted;
    for (const auto& [game, group] : groups)
    {
        Main staged;
        std::string owner;
        try
        {
            for (auto* item : group)
            {
                SyncRequest selected;
                selected.preview = request.preview;
                selected.modules = item->Modules();
                selected.edition = request.edition;
                selected.installation = request.installation;
                selected.privateRevision = request.privateRevision;
                selected.remoteGame = request.remoteGame;
                selected.remoteEdition = item->remoteEdition;
                auto& mapping = item->mapping = Bind(item->scope, target, selected, &index.bound);
                item->changed = Match(db, target, mapping, main, item->scope, selected, item->upload,
                                      item->result, &staged, &index);
                item->remoteEdition = mapping.remoteEdition;
                if ((!owner.empty() && owner != mapping.remoteGame) || owners.contains(mapping.remoteGame) ||
                    versions.contains(mapping.remoteEdition))
                {
                    throw Error(7, "IDENTITY_CONFLICT", "多个作品指向同一远端身份");
                }
                owner = mapping.remoteGame;
            }
            // 双向同步稍后会合并本机 ID。只接收本次获取时目标上已有的来源。
            if (!request.checkOnly && !request.privateRevision && !automation::Delegated() &&
                main.identities.contains(owner) &&
                std::ranges::any_of(group,
                                    [](const Selection* item)
                                    {
                                        return item->download && item->sessions;
                                    }))
            {
                const auto& work = main.identities.at(owner);
                checkSources(work);
                incoming[game] = RemoteSources(db, game, work);
            }
            if (group.front()->upload)
            {
                ValidateIdentities(staged);
                accepted.identities.merge(staged.identities);
                accepted.releases.merge(staged.releases);
                accepted.editions.merge(staged.editions);
            }
            owners[owner] = game;
            for (auto* item : group)
            {
                versions[item->remoteEdition] = item->scope.edition;
            }
        }
        catch (const Error& e)
        {
            if (!Conflict(e) ||
                ((!request.installation.empty() || !request.edition.empty() || request.games.size() == 1) &&
                 !(request.preview && e.code == "IDENTITY_CONFIRMATION_REQUIRED")))
            {
                throw;
            }
            for (auto* item : group)
            {
                item->error = e.code;
                blocked.insert(item->mapping.remoteGame);
                if (item->result.contains("candidates"))
                {
                    for (const auto& candidate : item->result.at("candidates"))
                    {
                        blocked.insert(candidate.at("game_id"));
                    }
                }
            }
        }
    }
    // 只在明确选择整个库时登记陌生作品。分类、修改集和后台变更不能扩大本机游戏库。
    Names imports;
    Names unavailable;
    auto existing = db.Prepare("SELECT id,game_id FROM editions");
    Index localOwners;
    while (existing.Step())
    {
        localOwners.emplace(existing.Text(0), existing.Text(1));
    }
    for (const auto& [edition, owner] : main.editions)
    {
        const auto local = index.bound.contains(edition) ? index.bound.at(edition) : edition;
        if ((localOwners.contains(local) && localOwners.at(local) != owner && !owners.contains(owner)) ||
            target.at("bindings").value(local, edition) != edition)
        {
            unavailable.insert(owner);
        }
    }
    if (discover)
    {
        for (const auto& [id, work] : main.identities)
        {
            if (owners.contains(id) || blocked.contains(id) || storage::ContainsPrivateData(db, work.dump()))
            {
                continue;
            }
            auto known = db.Prepare("SELECT 1 FROM games WHERE id=?1 UNION ALL SELECT 1 FROM sync_bindings "
                                    "WHERE remote_id=?2 AND remote_game=?1");
            known.Bind(1, id);
            known.Bind(2, target.at("id").get<std::string>());
            if (known.Step())
            {
                continue;
            }
            try
            {
                if (unavailable.contains(id))
                {
                    throw Error(7, "IDENTITY_CONFLICT", "远端版本与本机作品的归属冲突");
                }
                checkSources(work);
                incoming[id] = ImportIdentity(db, target, work, true);
                imports.insert(id);
            }
            catch (const Error& e)
            {
                if (!Conflict(e))
                {
                    throw;
                }
                auto& conflict = result["conflicts"].emplace_back();
                conflict["remote_game"] = id;
                conflict["error"] = e.code;
            }
        }
    }
    // 已匹配作品可以补登记远端的其他版本，版本精确操作和队列永远不扩展。
    Names extra;
    if (!request.checkOnly && request.installation.empty() && request.edition.empty() &&
        request.tickets.empty() && request.selection != "changed")
    {
        for (const auto& item : items)
        {
            if (item.error.empty() && item.sessions && item.download)
            {
                extra.insert(item.mapping.remoteGame);
            }
        }
    }
    // 之后向 items 追加版本会使分组中保存的指针无效。
    groups.clear();
    const auto& bound = index.bound;
    for (const auto& [edition, owner] : main.editions)
    {
        const bool add = imports.contains(owner);
        if ((!add && !extra.contains(owner)) || versions.contains(edition))
        {
            continue;
        }
        const auto game = add ? owner : owners.at(owner);
        const auto local = bound.contains(edition) ? bound.at(edition) : edition;
        if ((localOwners.contains(local) && localOwners.at(local) != game) || unavailable.contains(owner) ||
            storage::ContainsPrivateData(db, edition))
        {
            if (!storage::ContainsPrivateData(db, owner) && blocked.insert(owner).second)
            {
                auto& conflict = result["conflicts"].emplace_back();
                conflict["remote_game"] = owner;
                conflict["error"] = "IDENTITY_CONFLICT";
            }
            continue;
        }
        auto& item = items.emplace_back();
        item.scope.game = game;
        item.scope.edition = local;
        item.sessions = true;
        item.download = true;
        item.imported = true;
        item.newWork = add;
        item.remoteEdition = edition;
        item.mapping = Mapping(game, local, owner, edition);
        item.tickets["sessions"] = "";
        item.result["remote_game"] = owner;
        item.result["remote_title"] = main.identities.at(owner).at("title");
        item.result["identity_match"] = add ? "import" : "binding";
    }
    for (const auto& [id, work] : accepted.identities)
    {
        main.identities[id] = work;
    }
    for (const auto& [id, release] : accepted.releases)
    {
        main.releases[id] = release;
        main.editions[id] = accepted.editions.at(id);
    }
    ValidateIdentities(main);
    return incoming;
}

void CheckLocal(Database& db, const SelectionList& items)
{
    auto row = db.Prepare("SELECT 1 FROM accessible_games WHERE id=? AND revision=? AND deleted_at IS NULL");
    for (const auto& item : items)
    {
        if (item.imported || !item.error.empty())
        {
            continue;
        }
        row.Bind(1, item.scope.game);
        row.Bind(2, item.scope.gameRevision);
        if (!row.Step())
        {
            throw Error(7, "PLAN_CHANGED", "作品已变化，请重新预览");
        }
        row.Reset();
        if (item.saves)
        {
            save::Guard(db, item.scope.edition);
        }
    }
}

void Apply(Database& db, const Json& target, const SyncRequest& request, const SelectionList& items,
           Catalog& catalog, SessionIndex& records, TransferStore* store, const WorkSources& incoming)
{
    const auto id = target.at("id").get<std::string>();
    Transaction tx(db);
    CheckLocal(db, items);
    if (request.checkOnly)
    {
        Finish(db, target, items, request);
        tx.Commit();
        return;
    }
    Names received;
    for (const auto& item : items)
    {
        if (!item.error.empty())
        {
            continue;
        }
        const auto& mapping = item.mapping;
        if (!catalog.main.editions.contains(mapping.remoteEdition))
        {
            continue;
        }
        if (item.download && item.sessions)
        {
            if (received.insert(mapping.game).second)
            {
                if (item.newWork)
                {
                    ImportIdentity(db, target, catalog.main.identities.at(mapping.remoteGame), false);
                }
                else if (const auto found = incoming.find(mapping.game);
                         found != incoming.end() && StoreSources(db, mapping.game, found->second))
                {
                    storage::Touch(db, mapping.game);
                }
            }
            ImportSessions(db, target, Editions{mapping}, catalog.main, records);
        }
        else
        {
            Pin(db, target, mapping, catalog.main);
        }
        if (item.saves && request.event != "startup")
        {
            if (item.download)
            {
                SaveSnapshots(db, mapping, catalog.archive, "", id);
            }
            RecordSnapshotSync(db, id, mapping.remoteEdition, catalog.archive);
        }
    }
    if (store)
    {
        Baseline(db, id, store->markers, true);
    }
    Finish(db, target, items, request);
    tx.Commit();
    for (const auto& [game, sources] : incoming)
    {
        if (received.contains(game))
        {
            QueueMetadata(db, id, game, sources);
        }
    }
}

Json Transfer(Database& db, const fs::path& file, const Json& target, const SyncRequest& request,
              SelectionList items, TransferActivity& activity)
{
    const auto id = target.at("id").get<std::string>();
    const auto& options = target.at("options");
    const auto profile = fs::canonical(file).parent_path();
    const bool discover = !request.checkOnly && request.selection == "all" &&
                          (request.event.empty() || request.event == "startup") &&
                          request.modules != "saves" && options.at("scope") != "saves" &&
                          options.at("direction") != "upload";
    bool sessions = discover, saves = false;
    for (const auto& item : items)
    {
        sessions |= item.sessions;
        saves |= item.saves;
        activity.games.insert(item.scope.game);
    }
    const auto modules =
        !sessions && !saves
            ? request.modules.empty() ? options.at("scope").get<std::string>() : request.modules
            : Modules(sessions, saves);
    Json result;
    result["remote"] = request.remote;
    result["kind"] = target.at("kind");
    result["scope"] = modules;
    result["dry_run"] = request.preview;
    result["keep"] = target.at("keep");
    result["installation_id"] = request.installation;
    result["items"] = Json::array();
    result["conflicts"] = Json::array();
    result["changes"] = Json::array();
    result["failed"] = 0;
    if (!sessions && !saves)
    {
        result["publication"] = "unchanged";
        result["sync_state"] = ReviewRecords(db, target, items, request, Json());
        return result;
    }
    std::optional<Repository> git;
    std::optional<Cipher> cipher;
    std::optional<GitSaves> gitSaves;
    std::optional<TransferStore> store;
    std::optional<save::Objects> objects;
    Index refs, changes;
    Catalog catalog;
    auto& main = catalog.main;
    auto& archive = catalog.archive;
    Json revision;
    if (target.at("kind") == "git")
    {
        cipher.emplace(options, modules);
        git.emplace(Below(profile, "git/" + id), target.at("url"));
        refs = git->Fetch("", !saves);
        main = ReadMain(*git, refs, *cipher, modules);
        if ((target.at("repository_id") != "" && target.at("repository_id") != main.repository) ||
            (saves && main.header.value("saves_initialized", false) != refs.contains(savesRef)))
        {
            throw Error(7, "REPOSITORY_CHANGED", "目标身份变化或存档分支不完整");
        }
        revision = refs;
        if (main.repository.empty())
        {
            main.repository = NewId();
        }
        if (saves)
        {
            gitSaves.emplace(*git, *cipher, main.repository, Index());
            archive = ReadArchive(*gitSaves, refs, main);
        }
    }
    else
    {
        store.emplace(profile, target, request.preview, &activity, modules);
        Baseline(db, id, store->markers, false);
        revision["repository"] = store->fresh ? "" : store->repository;
        revision["markers"] = store->markers;
        catalog = ReadCatalog(*store, Diagnosis::None, modules);
    }
    if (saves)
    {
        objects.emplace(file);
    }
    const auto state = ReviewRecords(db, target, items, request, revision);
    if (request.preview)
    {
        result["sync_state"] = state;
    }
    const auto incomingSources = MatchWorks(db, target, request, items, main, discover, result);
    if (request.preview)
    {
        Names sites;
        for (const auto& [game, sources] : incomingSources)
        {
            for (const auto& [site, external] : sources)
            {
                sites.insert(site);
            }
        }
        if (!sites.empty())
        {
            result["metadata_sources"] = sites;
        }
    }
    SessionIndex records;
    for (const auto& [key, row] : main.sessions)
    {
        records[row.at("edition_id").get<std::string>()].emplace(key, row);
    }
    std::string device;
    if (store)
    {
        auto row = db.Prepare("SELECT id FROM current_device LIMIT 1");
        Require(row.Step());
        device = row.Text(0);
    }
    for (const auto& conflict : result.at("conflicts"))
    {
        auto& row = result["items"].emplace_back();
        row["remote_game"] = conflict.at("remote_game");
        row["ok"] = false;
        row["error"]["code"] = conflict.at("error");
        row["error"]["message"] = SyncHint(conflict.at("error").get<std::string>());
        row["error"]["exit_code"] = 7;
        row["error"]["retryable"] = false;
    }
    Names saveUploads, failed;
    bool sessionUpload = false, initialized = false;
    for (auto& item : items)
    {
        auto& info = item.result;
        const auto& mapping = item.mapping;
        const auto& edition = mapping.remoteEdition;
        info["game_id"] = item.scope.game;
        info["edition_id"] = item.scope.edition;
        info["remote_edition"] = edition;
        info["scope"] = item.Modules();
        info["trigger"] = item.trigger;
        info["direction"] = item.upload ? item.download ? "both" : "upload" : "download";
        info["ok"] = item.error.empty();
        if (!item.error.empty())
        {
            info["error"] = item.error;
            if (failed.insert(item.scope.game).second)
            {
                result["conflicts"].push_back(info);
            }
            info["error"] = Json::object();
            info["error"]["code"] = item.error;
            info["error"]["message"] = SyncHint(item.error);
            info["error"]["retryable"] = false;
            info["error"]["exit_code"] = item.error == "IDENTITY_CONFIRMATION_REQUIRED" ? 6 : 7;
            continue;
        }
        activity.games.insert(mapping.game);
        if (!main.editions.contains(edition))
        {
            info["archive"] = Statistics(Archive());
            info["range"] = Json::object();
            info["sessions"] = 0;
            info["remote_edition"] = "";
            continue;
        }
        const auto publish = [&](const std::string& domain, Json batch)
        {
            storage::Find(db, item.scope.game, item.scope.gameRevision);
            if (!initialized)
            {
                store->Initialize();
                initialized = true;
            }
            batch["edition_id"] = edition;
            batch["game_id"] = mapping.remoteGame;
            batch["device_id"] = device;
            batch["identity"] = main.identities.at(mapping.remoteGame);
            batch["release"] = main.releases.at(edition);
            auto& change = result["changes"].emplace_back();
            change["ref"] = domain;
            change["action"] = "publish";
            store->Publish(domain, std::move(batch));
        };
        auto& range = info["range"] = Json::object();
        info["sessions"] = 0;
        info["archive"] = Statistics(Archive());
        if (item.sessions)
        {
            auto& counts = range["sessions"];
            counts["editions"].push_back(edition);
            Records incoming, delta;
            if (item.download)
            {
                auto local = LocalSessions(db, mapping, nullptr);
                MergeSessions(local, records[edition], &incoming);
            }
            if (item.upload)
            {
                sessionUpload = true;
                MergeSessions(main.sessions, LocalSessions(db, mapping, &target), &delta);
                if (store &&
                    (item.changed || !delta.empty() || !catalog.published["sessions"].contains(edition)))
                {
                    Json batch;
                    batch["sessions"] = delta;
                    publish("sessions", std::move(batch));
                }
            }
            counts["upload"] = delta.size();
            counts["download"] = incoming.size();
            info["sessions"] = records[edition].size() +
                               std::ranges::count_if(delta,
                                                     [&](const auto& change)
                                                     {
                                                         return !records[edition].contains(change.first);
                                                     });
        }
        if (item.saves)
        {
            auto& counts = range["saves"];
            counts["edition_id"] = edition;
            counts["expire"] = 0;
            counts["upload"] = 0;
            auto deleted = MergeRemovals(db, mapping, archive, item.upload ? &target : nullptr, "");
            if (item.download && !request.checkOnly && request.event != "startup" && !request.preview &&
                store)
            {
                ImportFiles(*store, catalog, mapping, *objects, "");
            }
            if (item.upload)
            {
                saveUploads.insert(edition);
                const auto local = LocalSnapshots(db, mapping, target);
                if (!deleted.empty())
                {
                    counts["delete"] = deleted.size();
                }
                if (git)
                {
                    const auto before = archive.expired.size();
                    std::size_t added = 0;
                    MergeSnapshots(
                        [&](const std::string& key, const Json& row)
                        {
                            AddTree(archive, *gitSaves, key, StoreTree(*gitSaves, *objects, row));
                            ++added;
                        },
                        mapping, local, archive, target.at("keep"));
                    counts["upload"] = added;
                    counts["expire"] = archive.expired.size() - before;
                }
                else
                {
                    if (!initialized)
                    {
                        store->Initialize();
                        initialized = true;
                    }
                    auto delta = MergeSaves(*store, catalog, mapping, *objects, local, target.at("keep"));
                    counts["upload"] = delta.at("snapshots").size();
                    counts["expire"] = delta.at("expired").size();
                    if (!deleted.empty() || counts.at("upload") != 0 || counts.at("expire") != 0 ||
                        item.changed || !catalog.published["saves"].contains(edition))
                    {
                        if (!deleted.empty())
                        {
                            delta["deleted"] = std::move(deleted);
                        }
                        publish("saves", std::move(delta));
                    }
                }
            }
            if (item.download && !request.checkOnly && request.event != "startup" && !request.preview && git)
            {
                Download(*gitSaves, *objects, mapping, archive, "");
            }
            auto& stats = info["archive"] = VisibleArchive(db, Statistics(archive, edition), edition);
            counts["download"] = item.download ? IncomingSnapshots(db, stats.at("snapshots")) : 0;
            info["fork"] = std::ranges::any_of(stats.at("snapshots"),
                                               [](const Json& snapshot)
                                               {
                                                   return snapshot.at("conflict") == true;
                                               });
        }
    }
    // 预览成功列出待核对项，执行结果再按通用批量协议报告部分成功。
    if (!request.preview)
    {
        result["failed"] = result.at("items").size() + std::ranges::count_if(items,
                                                                             [](const Selection& item)
                                                                             {
                                                                                 return !item.error.empty();
                                                                             });
    }
    if (git && (sessionUpload || !saveUploads.empty()))
    {
        if (!saveUploads.empty())
        {
            main.deleted = archive.deleted;
            WriteArchive(*gitSaves, refs, main, archive, saveUploads, changes);
        }
        WriteMain(*git, refs, main, *cipher, changes, Modules(sessionUpload, !saveUploads.empty()));
        for (const auto& [ref, oid] : changes)
        {
            auto& change = result["changes"].emplace_back();
            change["ref"] = ref;
            change["action"] = oid.empty() ? "remove" : refs.contains(ref) ? "update" : "create";
        }
    }
    if (store)
    {
        result["transfer"] = store->Counts();
    }
    if (!request.preview)
    {
        CheckLocal(db, items);
        result["publication"] = git                                            ? git->Publish(refs, changes)
                                : initialized && !result.at("changes").empty() ? "published"
                                                                               : "unchanged";
        Apply(db, target, request, items, catalog, records, store ? &*store : nullptr, incomingSources);
    }
    if ((!request.installation.empty() || !request.edition.empty() || request.games.size() == 1) &&
        !items.empty())
    {
        result.update(items.front().result);
    }
    for (auto& item : items)
    {
        item.result.erase("archive");
        result["items"].push_back(std::move(item.result));
    }
    return result;
}
} // namespace

Json SyncRecords(Database& db, const fs::path& file, Json& target, const SyncRequest& request,
                 TransferActivity& activity)
{
    std::map<std::string, save::ScopeLock> locks;
    const auto items = Select(db, target, request, locks);
    const auto failed = [&](const Error& failure)
    {
        if (request.preview || request.privateRevision)
        {
            return;
        }
        try
        {
            Transaction tx(db);
            Finish(db, target, items, request, &failure);
            tx.Commit();
        }
        catch (const Error&)
        {
            // 写入队列本身也可能失败。保留导致本次传输中断的原始错误。
        }
    };
    for (int attempt = 1;; ++attempt)
    {
        try
        {
            activity.retries = attempt - 1;
            auto result = Transfer(db, file, target, request, items, activity);
            result["attempts"] = attempt;
            return result;
        }
        catch (const Error& e)
        {
            if (target.at("kind") == "git" && e.code == "REMOTE_CHANGED" && attempt < 4)
            {
                continue;
            }
            failed(e);
            throw;
        }
        catch (const Json::exception&)
        {
            const Error failure(11, "INVALID_REPOSITORY", "同步清单无效");
            failed(failure);
            throw;
        }
        catch (const fs::filesystem_error&)
        {
            const Error failure(9, "FILE_ACCESS_FAILED", "无法访问文件或目录");
            failed(failure);
            throw;
        }
    }
}
} // namespace atri::sync
