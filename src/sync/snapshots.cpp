#include "sync/snapshots.hpp"
#include "core/formats.hpp"
#include "sync/identity.hpp"

#include <set>

namespace atri::sync
{
namespace
{
void Anomaly(Archive& archive, const std::string& ref, const std::string& reason)
{
    Json item;
    item["ref"] = ref;
    item["reason"] = reason;
    archive.anomalies.push_back(item);
}

bool MatchesTag(const Repository& git, const std::string& commit, const std::string& tree)
{
    try
    {
        return git.Root(commit) == tree;
    }
    catch (const Error& error)
    {
        // 标签也可能指向普通提交或 Blob。保留原引用，让其余快照仍可检查。
        if (error.code != "INVALID_REPOSITORY" && error.code != "GIT_OBJECT_FAILED")
        {
            throw;
        }
        return false;
    }
}

void Forget(Archive& archive, const std::string& id)
{
    auto& expired = archive.expired[id];
    expired["edition_id"] = archive.snapshots.at(id).at("edition_id");
    expired["parent_id"] = archive.snapshots.at(id).at("parent_id");
    expired["tree"] = archive.trees.at(id);
    archive.retained.erase(id);
    archive.trees.erase(id);
    archive.snapshots.erase(id);
    archive.sizes.erase(id);
}

} // namespace

void ApplyDeletions(Archive& archive)
{
    for (const auto& [id, marker] : archive.deleted.items())
    {
        if (archive.snapshots.contains(id))
        {
            // 已知子树用于条件清理标签。仅有删除标记时不能据此删除未知引用。
            Forget(archive, id);
        }
        if (archive.expired.contains(id))
        {
            const auto& old = archive.expired.at(id);
            Require(old.at("edition_id") == marker.at("edition_id") &&
                    old.at("parent_id") == marker.at("parent_id"));
        }
    }
}

Json MergeRemovals(Database& db, const Mapping& mapping, Archive& archive, const Json* destination,
                   const std::string& selected)
{
    auto delta = Json::object();
    auto rows = db.Prepare(
        "SELECT id,parent_id,revision,deleted_by,source_remote FROM snapshot_removals WHERE edition_id=?");
    rows.Bind(1, mapping.edition);
    while (rows.Step())
    {
        const auto id = rows.Text(0);
        archive.omitted.insert(id);
        if (!destination || rows.Text(3).empty() || !CanForward(*destination, mapping, rows.Text(4), "saves"))
        {
            continue;
        }
        Json marker;
        marker["edition_id"] = mapping.remoteEdition;
        marker["parent_id"] = rows.Text(1);
        marker["revision"] = rows.Number(2);
        marker["deleted_by"] = rows.Text(3);
        if (MergeDeletion(archive.deleted, id, marker))
        {
            delta[id] = marker;
        }
    }
    if (!selected.empty() && (archive.omitted.contains(selected) || archive.deleted.contains(selected)))
    {
        throw Error(3, "SNAPSHOT_NOT_FOUND", "该快照已移除");
    }
    if (!delta.empty())
    {
        ApplyDeletions(archive);
    }
    return delta;
}

void AddTree(Archive& archive, GitSaves& saves, const std::string& id, const std::string& tree, bool verify)
{
    auto manifest = ReadTree(saves, id, tree, nullptr, &archive.sizes[id], verify);
    Require(manifest.at("id") == id && manifest.at("edition_id") == archive.retained.at(id).at("edition_id"));
    archive.snapshots.emplace(id, std::move(manifest));
    archive.trees.emplace(id, tree);
}

void Trim(Archive& archive, const std::string& edition, int keep, const std::set<std::string>& locked)
{
    std::set<std::string> all, parents;
    Index previous;
    for (const auto& [id, item] : archive.snapshots)
    {
        if (item.at("edition_id") == edition)
        {
            all.insert(id);
            // 中间快照过期后仍需沿逻辑父链找到较早的锁定快照，不能把它判为独立路线。
            auto parent = item.at("parent_id").get<std::string>();
            std::size_t steps = 0;
            while (archive.expired.contains(parent) || archive.deleted.contains(parent))
            {
                const auto& old = archive.expired.contains(parent) ? archive.expired.at(parent)
                                                                   : archive.deleted.at(parent);
                Require(++steps <= archive.expired.size() + archive.deleted.size() &&
                        old.at("edition_id") == edition);
                parent = old.at("parent_id");
            }
            previous[id] = parent;
            parents.insert(parent);
        }
    }
    std::vector<std::string> queue;
    for (const auto& id : all)
    {
        if (!parents.contains(id))
        {
            queue.push_back(id);
        }
    }
    // 从各条路线的末端向共同祖先走，设备时钟不参与选取。分叉末端单独保护。
    const auto tips = queue.size();
    std::set<std::string> visited;
    for (std::size_t i = 0; i < queue.size(); ++i)
    {
        const auto id = queue[i];
        if (!visited.insert(id).second)
        {
            continue;
        }
        const auto& parent = previous.at(id);
        if (all.contains(parent))
        {
            queue.push_back(parent);
        }
        auto& entry = archive.retained.at(id);
        if (i < tips && tips > 1)
        {
            entry["conflict"] = true;
            entry["locked"] = true;
        }
        if (entry.at("locked") || entry.at("conflict") || locked.contains(id) ||
            archive.snapshots.at(id).at("kind") != "automatic")
        {
            continue;
        }
        if (keep > 0)
        {
            --keep;
            continue;
        }
        Forget(archive, id);
    }
    Require(visited.size() == all.size());
}

namespace
{
Json Mapped(Json row, const Mapping& mapping, bool outbound)
{
    row["edition_id"] = outbound ? mapping.remoteEdition : mapping.edition;
    row["game_id"] = outbound ? mapping.remoteGame : mapping.game;
    return row;
}

bool Selected(const Json& row, const Mapping& mapping, const std::string& tag)
{
    return row.at("edition_id") == mapping.remoteEdition && (tag.empty() || row.at("id") == tag);
}
} // namespace

std::string Tag(const std::string& edition, const std::string& id)
{
    Require(Identifier(edition) && Identifier(id));
    return tagPrefix + edition + "/" + id;
}

bool ParseTag(std::string_view ref, std::string& edition, std::string& id)
{
    if (!ref.starts_with(tagPrefix))
    {
        return false;
    }
    ref.remove_prefix(std::string_view(tagPrefix).size());
    const auto slash = ref.find('/');
    if (slash == ref.npos)
    {
        return false;
    }
    const std::string first(ref.substr(0, slash));
    const std::string second(ref.substr(slash + 1));
    if (!Identifier(first) || !Identifier(second))
    {
        return false;
    }
    edition = first;
    id = second;
    return true;
}

Archive ReadArchive(GitSaves& saves, const Index& refs, const Main& main, Diagnosis diagnosis)
{
    const auto& git = saves.git;
    Archive archive;
    std::set<std::string> known;
    if (refs.contains(savesRef))
    {
        archive.root = git.Root(refs.at(savesRef));
        auto children = git.Children(archive.root);
        Require(children.contains("manifest.json"));
        archive.indexBlob = children.at("manifest.json");
        const auto bytes = saves.Read("index", archive.indexBlob);
        archive.indexDigest = Digest(bytes);
        auto manifest = Json::parse(bytes);
        CheckProtocol(manifest);
        Require(manifest.size() == 4 && manifest.at("repository_id") == main.repository &&
                manifest.at("snapshots").is_object() && manifest.at("expired").is_object());
        archive.retained = manifest.at("snapshots");
        archive.expired = manifest.at("expired");
        Require(diagnosis != Diagnosis::None || children.size() == archive.retained.size() + 1);
        for (const auto& [id, meta] : archive.retained.items())
        {
            const auto edition = meta.at("edition_id").get<std::string>();
            Require(Identifier(id) && main.editions.contains(edition) && !archive.expired.contains(id) &&
                    meta.size() == 3 && meta.at("locked").is_boolean() && meta.at("conflict").is_boolean());
            const auto tag = Tag(edition, id);
            known.insert(tag);
            if (diagnosis != Diagnosis::None && !children.contains(id + "/"))
            {
                Anomaly(archive, tag, "MISSING_OBJECT");
                continue;
            }
            Require(children.contains(id + "/"));
            const auto tree = children.at(id + "/");
            try
            {
                AddTree(archive, saves, id, tree, diagnosis == Diagnosis::Full);
                Require(archive.snapshots.at(id).at("game_id") == main.editions.at(edition));
            }
            catch (const Error& error)
            {
                if (diagnosis == Diagnosis::None || error.retryable)
                {
                    throw;
                }
                Anomaly(archive, tag, "DAMAGED_OBJECT");
            }
            catch (const Json::exception&)
            {
                if (diagnosis == Diagnosis::None)
                {
                    throw;
                }
                Anomaly(archive, tag, "DAMAGED_OBJECT");
            }
            if (!refs.contains(tag))
            {
                Anomaly(archive, tag, "missing");
            }
            else if (!MatchesTag(git, refs.at(tag), tree))
            {
                Anomaly(archive, tag, "mismatch");
            }
        }
        if (diagnosis != Diagnosis::None && children.size() != archive.retained.size() + 1)
        {
            Anomaly(archive, savesRef, "INVALID_REPOSITORY");
        }
        for (const auto& [id, meta] : archive.expired.items())
        {
            const auto tag = Tag(meta.at("edition_id"), id);
            Require(meta.size() == 3 && meta.at("tree").is_string() &&
                    (meta.at("parent_id") == "" || Identifier(meta.at("parent_id"))));
            known.insert(tag);
            if (refs.contains(tag))
            {
                Anomaly(archive, tag,
                        MatchesTag(git, refs.at(tag), meta.at("tree")) ? "cleanup_pending" : "mismatch");
            }
        }
    }
    for (const auto& [name, value] : refs)
    {
        if (name.starts_with(tagPrefix) && !known.contains(name))
        {
            Anomaly(archive, name, "orphan");
        }
    }
    archive.deleted = main.deleted;
    ApplyDeletions(archive);
    return archive;
}

Json Statistics(const Archive& archive, const std::string& edition, const std::string& selected)
{
    Json result;
    result["snapshots"] = Json::array();
    result["anomalies"] = archive.anomalies;
    result["expired"] = Json::array();
    result["deleted"] = Json::object();
    for (const auto& [id, marker] : archive.deleted.items())
    {
        if ((edition.empty() || marker.at("edition_id") == edition) && (selected.empty() || id == selected))
        {
            result["deleted"][id] = marker;
        }
    }
    for (const auto& [id, meta] : archive.expired.items())
    {
        if (!archive.deleted.contains(id) && (edition.empty() || meta.at("edition_id") == edition) &&
            (selected.empty() || selected == id))
        {
            result["expired"].push_back(id);
        }
    }
    Sizes objects;
    std::uint64_t logical = 0, unique = 0;
    for (const auto& [id, row] : archive.snapshots)
    {
        if ((!edition.empty() && row.at("edition_id") != edition) || (!selected.empty() && selected != id))
        {
            continue;
        }
        auto item = archive.retained.at(id);
        item["id"] = id;
        item["kind"] = row.at("kind");
        item["device_id"] = row.at("device_id");
        item["parent_id"] = row.at("parent_id");
        item["created_at"] = row.at("created_at");
        item["size"] = row.at("size");
        logical += row.at("size").get<std::uint64_t>();
        result["snapshots"].push_back(item);
        const auto& sizes = archive.sizes.at(id);
        objects.insert(sizes.begin(), sizes.end());
    }
    for (const auto& [oid, bytes] : objects)
    {
        unique += bytes;
    }
    result["logical_bytes"] = logical;
    result["unique_bytes"] = unique;
    result["content_blobs"] = objects.size();
    return result;
}

Json GitScopes(const Repository& git, const Index& refs, const Main& main, const Archive& archive,
               Json* games)
{
    struct Scope
    {
        std::uint64_t logical = 0;
        std::size_t count = 0;
        std::size_t anomalies = 0;
        Sizes blobs;
        Index roots;
    };
    std::map<std::string, Scope> scopes;
    for (const auto& [edition, game] : main.editions)
    {
        scopes.try_emplace(edition);
    }
    for (const auto& [id, row] : archive.snapshots)
    {
        auto& scope = scopes.at(row.at("edition_id"));
        scope.logical += row.at("size").get<std::uint64_t>();
        ++scope.count;
        const auto& blobs = archive.sizes.at(id);
        scope.blobs.insert(blobs.begin(), blobs.end());
        // 汇总中的子树不依赖独立标签。即使标签缺失也必须计入该版本。
        scope.roots[id] = archive.trees.at(id);
    }
    std::string edition, snapshot;
    for (const auto& [ref, oid] : refs)
    {
        if (ParseTag(ref, edition, snapshot))
        {
            scopes[edition].roots[ref] = oid;
        }
    }
    for (const auto& item : archive.anomalies)
    {
        if (ParseTag(item.at("ref").get_ref<const std::string&>(), edition, snapshot))
        {
            ++scopes[edition].anomalies;
        }
    }
    auto describe = [&](const Scope& scope)
    {
        std::uint64_t unique = 0;
        for (const auto& [oid, bytes] : scope.blobs)
        {
            unique += bytes;
        }
        Json item;
        item["snapshots"] = scope.count;
        item["logical_bytes"] = scope.logical;
        item["unique_bytes"] = unique;
        item["content_blobs"] = scope.blobs.size();
        item["tag_anomalies"] = scope.anomalies;
        item["reachable_bytes"] = git.Reachable(scope.roots);
        return item;
    };
    auto result = Json::object();
    for (const auto& [key, scope] : scopes)
    {
        result[key] = describe(scope);
    }
    if (games)
    {
        *games = Json::object();
        std::map<std::string, std::set<std::string>> groups;
        for (const auto& [key, owner] : main.editions)
        {
            groups[main.canonical.at(owner)].insert(key);
        }
        for (const auto& [game, editions] : groups)
        {
            if (editions.size() == 1)
            {
                (*games)[game] = result.at(*editions.begin());
                continue;
            }
            // 多版本可能共用内容和树。对根的并集只计算一次可达体积。
            Scope combined;
            for (const auto& key : editions)
            {
                const auto& scope = scopes.at(key);
                combined.logical += scope.logical;
                combined.count += scope.count;
                combined.anomalies += scope.anomalies;
                combined.blobs.insert(scope.blobs.begin(), scope.blobs.end());
                combined.roots.insert(scope.roots.begin(), scope.roots.end());
            }
            (*games)[game] = describe(combined);
        }
    }
    return result;
}

Records LocalSnapshots(Database& db, const Mapping& mapping, const Json& target)
{
    auto rows = db.Prepare("SELECT id,manifest,locked,source_remote FROM snapshots WHERE edition_id=? "
                           "AND id NOT IN (SELECT id FROM snapshot_removals)");
    rows.Bind(1, mapping.edition);
    Records result;
    while (rows.Step())
    {
        if (!CanForward(target, mapping, rows.Text(3), "saves"))
        {
            continue;
        }
        auto item = Json::parse(rows.Text(1));
        if (item.at("kind") == "rollback")
        {
            continue;
        }
        Require(item.at("id") == rows.Text(0) && item.at("game_id") == mapping.game &&
                item.at("edition_id") == mapping.edition);
        item["locked"] = rows.Number(2) != 0;
        result.emplace(rows.Text(0), Mapped(std::move(item), mapping, true));
    }
    return result;
}

void MergeSnapshots(const std::function<void(const std::string&, const Json&)>& add, const Mapping& mapping,
                    const Records& local, Archive& archive, int keep)
{
    for (const auto& [id, value] : local)
    {
        if (archive.deleted.contains(id))
        {
            const auto& marker = archive.deleted.at(id);
            Require(marker.at("edition_id") == mapping.remoteEdition &&
                    marker.at("parent_id") == value.at("parent_id"));
            continue;
        }
        if (archive.expired.contains(id))
        {
            Require(archive.expired.at(id).at("edition_id") == mapping.remoteEdition);
            continue;
        }
        auto item = value;
        const auto locked = item.at("locked").get<bool>();
        item.erase("locked");
        if (archive.snapshots.contains(id))
        {
            if (archive.snapshots.at(id) != item)
            {
                throw Error(7, "SNAPSHOT_CONFLICT", "相同快照 ID 的内容不同，拒绝覆盖");
            }
            if (locked)
            {
                archive.retained.at(id)["locked"] = true;
            }
            continue;
        }
        auto& entry = archive.retained[id];
        entry["edition_id"] = mapping.remoteEdition;
        entry["locked"] = locked;
        entry["conflict"] = false;
        add(id, item);
    }
    Trim(archive, mapping.remoteEdition, keep);
}

void WriteArchive(const GitSaves& saves, const Index& refs, const Main& main, const Archive& archive,
                  const Names& editions, Index& changes)
{
    const auto& git = saves.git;
    for (const auto& issue : archive.anomalies)
    {
        if (issue.at("reason") == "mismatch")
        {
            throw Error(7, "TAG_CONFLICT", "受管标签与汇总内容不符，已停止发布");
        }
    }
    for (const auto& [id, meta] : archive.retained.items())
    {
        if (!editions.contains(meta.at("edition_id").get<std::string>()))
        {
            continue;
        }
        const auto tag = Tag(meta.at("edition_id"), id);
        const auto& tree = archive.trees.at(id);
        if (!refs.contains(tag))
        {
            changes[tag] = git.Commit(tree);
        }
        else if (git.Root(refs.at(tag)) != tree)
        {
            throw Error(7, "TAG_CONFLICT", "既有标签指向不同内容，保留原引用");
        }
    }
    for (const auto& [id, meta] : archive.expired.items())
    {
        const auto tag = Tag(meta.at("edition_id"), id);
        if (editions.contains(meta.at("edition_id").get<std::string>()) && refs.contains(tag))
        {
            Require(meta.at("tree") == git.Root(refs.at(tag)));
            changes[tag] = "";
        }
    }
    Json index;
    index["protocol_version"] = sync_protocol_version;
    index["repository_id"] = main.repository;
    index["snapshots"] = archive.retained;
    index["expired"] = archive.expired;
    Index files;
    // 重新加密会生成新随机数。未变的索引必须复用已认证的 Blob，避免空同步也改写分支。
    const auto bytes = index.dump();
    files["manifest.json"] =
        Digest(bytes) == archive.indexDigest ? archive.indexBlob : saves.Write("index", bytes);
    const auto tree = git.Tree(files, archive.trees);
    if (tree != archive.root)
    {
        changes[savesRef] = git.Commit(tree);
    }
}

void Download(GitSaves& saves, const save::Objects& objects, const Mapping& mapping, const Archive& archive,
              const std::string& tag)
{
    for (const auto& [id, item] : archive.snapshots)
    {
        if (archive.omitted.contains(id) || !Selected(item, mapping, tag))
        {
            continue;
        }
        // 本地已持有且内容相符的对象无需再次解包 Git 树。
        for (const auto& [path, entry] : item.at("entries").items())
        {
            if (!std::filesystem::exists(objects.Path(entry.at("digest"))))
            {
                Require(ReadTree(saves, id, archive.trees.at(id), &objects) == item);
                break;
            }
            objects.Verify(entry);
        }
    }
}

void RecordSnapshotSync(Database& db, const std::string& remote, const std::string& edition,
                        const Archive& archive, const std::string& selected)
{
    // 只记已确认的结果。单份取回没有核对其他快照，不能覆盖它们上一次的记录。
    auto states = Json::object();
    const auto collect = [&](const Json& records, const char* state)
    {
        for (const auto& [id, meta] : records.items())
        {
            if (meta.at("edition_id") == edition && (selected.empty() || selected == id))
            {
                states[id] = state;
            }
        }
    };
    collect(archive.retained, "present");
    collect(archive.expired, "expired");
    collect(archive.deleted, "deleted");
    if (states.empty())
    {
        return;
    }
    auto update = db.Prepare(R"sql(
        INSERT INTO snapshot_sync(snapshot_id,remote_id,state,checked_at)
        SELECT s.id,b.remote_id,j.value,strftime('%Y-%m-%dT%H:%M:%fZ','now')
          FROM json_each(?1) j JOIN snapshots s ON s.id=j.key
          JOIN sync_bindings b ON b.edition_id=s.edition_id
         WHERE b.remote_id=?2 AND b.remote_edition=?3
        ON CONFLICT(snapshot_id,remote_id) DO UPDATE SET state=excluded.state,checked_at=excluded.checked_at
    )sql");
    update.Bind(1, states.dump());
    update.Bind(2, remote);
    update.Bind(3, edition);
    update.Step();
}

namespace
{
void SaveDeletions(Database& db, const Mapping& mapping, const Json& deleted, const std::string& source)
{
    if (deleted.empty())
    {
        return;
    }
    auto check = db.Prepare(R"sql(
        SELECT edition_id,json_extract(manifest,'$.parent_id') FROM snapshots WHERE id=?1
        UNION ALL SELECT edition_id,parent_id FROM snapshot_removals WHERE id=?1
    )sql");
    auto save = db.Prepare(R"sql(
        INSERT INTO snapshot_removals(id,edition_id,parent_id,revision,deleted_by,source_remote) VALUES(?,?,?,?,?,?)
        ON CONFLICT(id) DO UPDATE SET revision=excluded.revision, deleted_by=excluded.deleted_by,
            source_remote=excluded.source_remote
        WHERE deleted_by='' OR (revision,deleted_by)<(excluded.revision,excluded.deleted_by)
    )sql");
    // 其他设备不能破坏本机锁定、当前进度、路线或恢复日志。受保护副本不再发布。
    auto drop = db.Prepare(R"sql(
        DELETE FROM snapshots WHERE id=?1 AND locked=0
            AND NOT EXISTS(SELECT 1 FROM save_heads WHERE snapshot_id=?1)
            AND NOT EXISTS(SELECT 1 FROM routes WHERE snapshot_id=?1)
            AND NOT EXISTS(SELECT 1 FROM restore_journal WHERE previous_id=?1 OR target_id=?1)
    )sql");
    for (const auto& [id, marker] : deleted.items())
    {
        if (marker.at("edition_id") != mapping.remoteEdition)
        {
            continue;
        }
        check.Bind(1, id);
        while (check.Step())
        {
            Require(check.Text(0) == mapping.edition && marker.at("parent_id") == check.Text(1));
        }
        check.Reset();
        save.Bind(1, id);
        save.Bind(2, mapping.edition);
        save.Bind(3, marker.at("parent_id").get<std::string>());
        save.Bind(4, marker.at("revision").get<std::int64_t>());
        save.Bind(5, marker.at("deleted_by").get<std::string>());
        save.Bind(6, source);
        save.Step();
        save.Reset();
        drop.Bind(1, id);
        drop.Step();
        drop.Reset();
    }
}
} // namespace

void SaveSnapshots(Database& db, const Mapping& mapping, const Archive& archive, const std::string& tag,
                   const std::string& source)
{
    if (tag.empty())
    {
        SaveDeletions(db, mapping, archive.deleted, source);
    }
    auto omitted = db.Prepare("SELECT 1 FROM snapshot_removals WHERE id=? AND edition_id=?");
    for (const auto& [id, item] : archive.snapshots)
    {
        if (!Selected(item, mapping, tag))
        {
            continue;
        }
        // 传输期间本机也可能完成移除，持有写锁后重新检查。
        omitted.Bind(1, id);
        omitted.Bind(2, mapping.edition);
        const bool removed = omitted.Step();
        omitted.Reset();
        if (removed)
        {
            if (!tag.empty())
            {
                throw Error(3, "SNAPSHOT_NOT_FOUND", "该快照已移除");
            }
            continue;
        }
        const auto& meta = archive.retained.at(id);
        const bool locked = meta.at("locked") || meta.at("conflict");
        auto manifest = Mapped(item, mapping, false);
        auto current = db.Prepare("SELECT manifest,locked FROM snapshots WHERE id=?");
        current.Bind(1, id);
        if (current.Step())
        {
            Require(Json::parse(current.Text(0)) == manifest);
            if (locked && !current.Number(1))
            {
                auto update = db.Prepare("UPDATE snapshots SET locked=1,revision=revision+1 WHERE id=?");
                update.Bind(1, id);
                update.Step();
            }
            continue;
        }
        // 下载进入时间线，不改动本机当前进度，也不授予远端路径写入权限。
        auto add = db.Prepare(
            "INSERT INTO snapshots(id,edition_id,manifest,locked,source_remote) VALUES(?,?,?,?,?)");
        add.Bind(1, id);
        add.Bind(2, mapping.edition);
        add.Bind(3, manifest.dump());
        add.Bind(4, locked);
        add.Bind(5, source);
        add.Step();
    }
}
} // namespace atri::sync
