#include "sync/catalog.hpp"
#include "sync/identity.hpp"
#include <algorithm>

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
struct ContentSize
{
    std::uint64_t logical = 0, unique = 0, chunks = 0;
    Names files, objects;

    void Add(const Json& file)
    {
        const auto bytes = file.at("size").get<std::uint64_t>();
        Require(bytes <= UINT64_MAX - logical);
        logical += bytes;
        if (files.insert(file.at("digest")).second)
        {
            unique += bytes;
        }
        // 分块按目标对象 ID 去重。清单只有明文长度，不能据此推算密文或磁盘占用。
        for (const auto& part : file.at("parts"))
        {
            if (objects.insert(part.at("object")).second)
            {
                chunks += part.at("size").get<std::uint64_t>();
            }
        }
    }
};

struct Usage
{
    ContentSize saves, game;

    void Describe(Json& row) const
    {
        row["logical_bytes"] = saves.logical;
        row["unique_bytes"] = saves.unique;
        row["save_chunk_bytes"] = saves.chunks;
        row["game_bytes"] = game.logical;
        row["game_unique_bytes"] = game.unique;
        row["game_chunk_bytes"] = game.chunks;
    }
};

void AddSave(Archive& archive, const Json& row, const Json& meta)
{
    const auto id = row.at("id").get<std::string>();
    ValidateSnapshot(row);
    Require(meta.size() == 3 && meta.at("edition_id") == row.at("edition_id") &&
            meta.at("locked").is_boolean() && meta.at("conflict").is_boolean());
    const auto [it, added] = archive.snapshots.emplace(id, row);
    if (!added)
    {
        Require(it->second == row);
        auto& previous = archive.retained.at(id);
        previous["locked"] = previous.at("locked").get<bool>() || meta.at("locked").get<bool>();
        previous["conflict"] = previous.at("conflict").get<bool>() || meta.at("conflict").get<bool>();
        return;
    }
    archive.retained[id] = meta;
    archive.trees[id] = Digest(row.dump());
    auto& sizes = archive.sizes[id];
    for (const auto& [name, entry] : row.at("entries").items())
    {
        sizes[entry.at("digest")] = entry.at("size");
    }
}

void CheckFile(TransferStore& store, const std::string& domain, const Json& file, Diagnosis diagnosis,
               Index& failures)
{
    try
    {
        store.ValidateFile(domain, file, diagnosis);
    }
    catch (const Error& error)
    {
        if (diagnosis == Diagnosis::None ||
            (error.code != "MISSING_OBJECT" && error.code != "DAMAGED_OBJECT"))
        {
            throw;
        }
        failures[file.at("digest")] = error.code;
    }
}

void ObjectIssue(Archive& archive, const std::string& edition, const std::string& id, const std::string& code,
                 const char* scope)
{
    auto& item = archive.anomalies.emplace_back();
    item["edition_id"] = edition;
    item["object_id"] = id;
    item["reason"] = code;
    item["scope"] = scope;
}

void ReadSaves(TransferStore& store, Catalog& catalog, const Json& batch, Diagnosis diagnosis,
               Index& failures)
{
    auto& archive = catalog.archive;
    Require(batch.at("snapshots").is_object() && batch.at("expired").is_object() &&
            batch.at("files").is_object());
    if (batch.contains("deleted"))
    {
        Require(batch.at("deleted").is_object());
        for (const auto& [id, marker] : batch.at("deleted").items())
        {
            Require(marker.at("edition_id") == batch.at("edition_id"));
            MergeDeletion(archive.deleted, id, marker);
        }
    }
    for (const auto& [id, value] : batch.at("snapshots").items())
    {
        const auto& row = value.at("manifest");
        Require(row.at("id") == id && row.at("edition_id") == batch.at("edition_id") &&
                row.at("game_id") == batch.at("game_id"));
        AddSave(archive, row, value.at("meta"));
    }
    for (const auto& [id, value] : batch.at("expired").items())
    {
        Require(Identifier(id) && value.at("edition_id") == batch.at("edition_id") &&
                (value.at("parent_id") == "" || Identifier(value.at("parent_id"))) &&
                ValidDigest(value.at("tree")) &&
                (!archive.expired.contains(id) || archive.expired.at(id) == value));
        archive.expired[id] = value;
    }
    for (const auto& [digest, file] : batch.at("files").items())
    {
        Require(file.at("digest") == digest);
        CheckFile(store, "saves", file, diagnosis, failures);
        auto [it, added] = catalog.files.emplace(digest, file);
        // 并发加密相同明文可产生不同对象 ID，整件摘要和长度必须一致。
        Require(added || it->second.at("size") == file.at("size"));
    }
}

void ReadGame(TransferStore& store, Catalog& catalog, const std::string& marker, const Json& batch,
              Diagnosis diagnosis)
{
    const auto& files = batch.at("files");
    Require(files.is_object() && !files.empty());
    Names paths;
    Index failures;
    for (const auto& [path, file] : files.items())
    {
        Require(path.size() < 32768 && std::ranges::count(path, '/') < 128);
        std::size_t pos = 0;
        for (;;)
        {
            const auto end = path.find('/', pos);
            const auto part = path.substr(pos, end - pos);
            RequireComponent(part);
            Require(storage::PathKey(FromUtf8(part)) != ".git");
            if (end == std::string::npos)
            {
                break;
            }
            pos = end + 1;
        }
        const auto key = storage::PathKey(FromUtf8(path));
        Require(paths.insert(key).second);
        CheckFile(store, "game", file, diagnosis, failures);
    }
    for (const auto& key : paths)
    {
        auto next = paths.lower_bound(key + "/");
        Require(next == paths.end() || !next->starts_with(key + "/"));
    }
    const auto id = marker.substr(marker.size() - 64);
    for (const auto& [digest, code] : failures)
    {
        ObjectIssue(catalog.archive, batch.at("edition_id"), id, code, "game");
    }
    catalog.games.emplace(id, batch);
}
} // namespace

Catalog ReadCatalog(TransferStore& store, Diagnosis diagnosis, const std::string& modules)
{
    Catalog catalog;
    Index failures;
    catalog.main.repository = store.repository;
    for (const auto& marker : store.markers)
    {
        // 先按完成标志过滤，避免为时间同步读取存档清单、文件块或密钥。
        if (!marker.starts_with("a6-d-") || marker.starts_with("a6-d-library-") ||
            (modules != "all" && (marker.starts_with("a6-d-game-") ||
                                  (modules != "both" && !marker.starts_with("a6-d-" + modules + "-")))))
        {
            continue;
        }
        const auto batch = store.Manifest(marker);
        const auto edition = batch.at("edition_id").get<std::string>();
        const auto game = batch.at("game_id").get<std::string>();
        const auto& identity = batch.at("identity");
        const auto& release = batch.at("release");
        Require(!identity.contains("edition_id") && identity.at("game_id") == game &&
                release.at("game_id") == game && release.at("edition_id") == edition);
        AddIdentity(catalog.main, identity);
        AddIdentity(catalog.main, release);
        catalog.published[batch.at("type").get<std::string>()].insert(edition);
        if (batch.at("type") == "sessions")
        {
            Require(batch.at("sessions").is_object());
            for (const auto& [id, row] : batch.at("sessions").items())
            {
                ValidateSession(row);
                Require(row.at("id") == id && row.at("edition_id") == edition);
            }
            MergeSessions(catalog.main.sessions, batch.at("sessions").get<Records>());
        }
        else if (batch.at("type") == "saves")
        {
            ReadSaves(store, catalog, batch, diagnosis, failures);
        }
        else
        {
            ReadGame(store, catalog, marker, batch, diagnosis);
        }
    }
    ValidateIdentities(catalog.main);
    ResolveMerges(catalog.main);
    auto& archive = catalog.archive;
    for (const auto& [id, value] : archive.expired.items())
    {
        if (archive.snapshots.contains(id))
        {
            const auto& row = archive.snapshots.at(id);
            Require(row.at("edition_id") == value.at("edition_id") &&
                    row.at("parent_id") == value.at("parent_id") && value.at("tree") == archive.trees.at(id));
            archive.snapshots.erase(id);
            archive.trees.erase(id);
            archive.retained.erase(id);
            archive.sizes.erase(id);
        }
    }
    ApplyDeletions(archive);
    for (const auto& [id, sizes] : archive.sizes)
    {
        for (const auto& [digest, size] : sizes)
        {
            if (diagnosis != Diagnosis::None &&
                (failures.contains(digest) || !catalog.files.contains(digest)))
            {
                ObjectIssue(archive, archive.retained.at(id).at("edition_id"), id,
                            failures.contains(digest) ? failures.at(digest) : "MISSING_OBJECT", "saves");
                continue;
            }
            Require(catalog.files.contains(digest) && catalog.files.at(digest).at("size") == size);
        }
    }
    return catalog;
}

Json Summary(const Catalog& catalog, Diagnosis diagnosis)
{
    auto result = Statistics(catalog.archive);
    result["repository_id"] = catalog.main.repository;
    DescribeIdentities(catalog.main, result);
    Usage total;
    std::map<std::string, Usage> groups;
    if (diagnosis == Diagnosis::None)
    {
        for (const auto& [id, owner] : catalog.main.canonical)
        {
            groups.try_emplace(owner);
        }
        for (const auto& [id, snapshot] : catalog.archive.snapshots)
        {
            auto& usage = groups.at(catalog.main.canonical.at(snapshot.at("game_id")));
            for (const auto& [name, entry] : snapshot.at("entries").items())
            {
                const auto& file = catalog.files.at(entry.at("digest"));
                usage.saves.Add(file);
                total.saves.Add(file);
            }
        }
    }
    result["games"] = Json::array();
    for (const auto& [id, batch] : catalog.games)
    {
        Json row;
        row["batch"] = id;
        row["edition_id"] = batch.at("edition_id");
        row["device_id"] = batch.at("device_id");
        row["files"] = batch.at("files").size();
        if (diagnosis == Diagnosis::None)
        {
            auto& usage = groups.at(catalog.main.canonical.at(batch.at("game_id")));
            ContentSize body;
            for (const auto& file : batch.at("files"))
            {
                usage.game.Add(file);
                total.game.Add(file);
                body.Add(file);
            }
            row["game_bytes"] = body.logical;
            row["game_unique_bytes"] = body.unique;
            row["game_chunk_bytes"] = body.chunks;
        }
        result["games"].push_back(row);
    }
    if (diagnosis == Diagnosis::None)
    {
        total.Describe(result);
        auto& games = result["game_storage"] = Json::object();
        for (const auto& [game, usage] : groups)
        {
            usage.Describe(games[game]);
        }
    }
    return result;
}

void ImportFiles(TransferStore& store, const Catalog& catalog, const Mapping& mapping,
                 const save::Objects& objects, const std::string& selected)
{
    for (const auto& [id, row] : catalog.archive.snapshots)
    {
        if (catalog.archive.omitted.contains(id) || row.at("edition_id") != mapping.remoteEdition ||
            (!selected.empty() && id != selected))
        {
            continue;
        }
        for (const auto& [name, entry] : row.at("entries").items())
        {
            const auto digest = entry.at("digest").get<std::string>();
            const auto path = objects.Path(digest);
            if (fs::exists(path))
            {
                objects.Verify(entry);
                continue;
            }
            fs::create_directories(path.parent_path());
            const auto temp = Below(path.parent_path(), NewId() + ".partial");
            try
            {
                store.Download("saves", catalog.files.at(digest), temp);
                Require(objects.Put(temp, true) == entry);
                fs::remove(temp);
            }
            catch (...)
            {
                std::error_code ignored;
                fs::remove(temp, ignored);
                throw;
            }
        }
    }
}

Json MergeSaves(TransferStore& store, Catalog& catalog, const Mapping& mapping, const save::Objects& objects,
                const Records& local, int keep)
{
    auto& archive = catalog.archive;
    const auto before = archive.retained;
    const auto oldExpired = archive.expired;
    MergeSnapshots(
        [&](const std::string& id, const Json& row)
        {
            AddSave(archive, row, archive.retained.at(id));
        },
        mapping, local, archive, keep);
    Json delta;
    auto& snapshots = delta["snapshots"] = Json::object();
    auto& files = delta["files"] = Json::object();
    auto& expired = delta["expired"] = Json::object();
    for (const auto& [id, meta] : archive.retained.items())
    {
        if (meta.at("edition_id") != mapping.remoteEdition || (before.contains(id) && before.at(id) == meta))
        {
            continue;
        }
        auto& value = snapshots[id];
        value["manifest"] = archive.snapshots.at(id);
        value["meta"] = meta;
        for (const auto& [name, entry] : value.at("manifest").at("entries").items())
        {
            const auto digest = entry.at("digest").get<std::string>();
            if (!catalog.files.contains(digest))
            {
                auto file = store.Upload("saves", objects.Verify(entry));
                Require(file.at("digest") == digest && file.at("size") == entry.at("size"));
                catalog.files.emplace(digest, file);
                files[digest] = std::move(file);
            }
        }
    }
    for (const auto& [id, meta] : archive.expired.items())
    {
        if (!oldExpired.contains(id))
        {
            expired[id] = meta;
        }
    }
    return delta;
}
} // namespace atri::sync
