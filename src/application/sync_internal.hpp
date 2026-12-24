#pragma once

#include "application/save_internal.hpp"
#include "application/sync.hpp"
#include "sync/records.hpp"
#include "sync/storage.hpp"
#include <functional>
#include <optional>

namespace atri::sync
{
std::string SyncHint(std::string_view code);
Index CollectionGames(Database& db, const std::string& collection, const std::vector<std::string>& exclude);
Json RoutePolicy(Database& db, const std::string& remote, const std::string& game, const Json& options);
struct Archive;
struct TransferActivity;
Json TrackTransfer(Database& db, const Json& target, bool record,
                   const std::function<Json(TransferActivity&)>& action);
std::uint64_t CacheBytes(const std::filesystem::path& root);
Json Progress(Database& db, const save::Scope& scope, const Json& target, const SyncRequest& request,
              const Mapping& mapping, Archive& archive, const Json& revision,
              const std::function<void()>& download);
Json VisibleArchive(Database& db, Json summary, const std::string& edition);
std::string ReviewState(Database& db, const save::Scope& scope, const Json& target,
                        const SyncRequest& request, const Json& remote);
struct IdentityIndex
{
    IdentityIndex(Database& db, const Json& target, const Main& main);
    Index bound;
    Index owners;
    std::map<std::string, Index> links;
    std::map<std::pair<std::string, std::string>, Names> external;
};
Mapping Bind(const save::Scope& scope, const Json& target, const SyncRequest& request,
             const Index* reverse = nullptr);
bool Match(Database& db, const Json& target, Mapping& mapping, Main& main, const save::Scope& scope,
           const SyncRequest& request, bool upload, Json& result, Main* staged = nullptr,
           const IdentityIndex* index = nullptr);
using Editions = std::vector<Mapping>;
Editions MapEditions(Database& db, const Json& target, const IdentityIndex& index, const std::string& game,
                     const std::string& remoteGame, const Names& editions);
Json ImportWork(Database& db, const Json& target, const Main& main, const SyncRequest& request);
void ImportSessions(Database& db, const Json& target, const Editions& editions, const Main& main);
using SessionIndex = std::map<std::string, Records>;
void ImportSessions(Database& db, const Json& target, const Editions& editions, const Main& main,
                    SessionIndex& records);
Fields RemoteSources(Database& db, const std::string& game, const Json& work, const IdentityIndex& index);
bool StoreSources(Database& db, const std::string& game, const Fields& sources);
struct WorkImport
{
    std::string game;
    std::int64_t revision = 0;
    Fields sources;
    Editions editions;
};
std::optional<WorkImport> PlanImport(Database& db, const Json& target, const Main& main,
                                     const IdentityIndex& index, const std::string& id, const Names& editions,
                                     const SyncRequest& request);
void ImportIdentity(Database& db, const Json& work, const std::string& game, std::int64_t revision,
                    const Fields& sources);
bool MetadataReady(Database& db, const std::string& game, const Fields& sources);
void QueueMetadata(Database& db, const std::string& remote, const std::string& game, const Fields& sources);
Json SyncRecords(Database& db, const std::filesystem::path& file, Json& target, const SyncRequest& request,
                 TransferActivity& activity);
std::size_t IncomingSnapshots(Database& db, const Json& snapshots);
void SessionSummary(const Main& main, const Mapping& mapping, Json& result, bool include);
void Pin(Database& db, const Json& target, const Mapping& mapping, const Main& main);
void PinRepository(Database& db, const std::string& id, const std::string& repository);
void Baseline(Database& db, const std::string& id, const Names& markers, bool save);
Json StandardTarget(Database& db, const std::filesystem::path& file, const Json& target,
                    const SyncRequest& request, bool inspect, Diagnosis diagnosis,
                    TransferActivity& activity);
Result<Json> CheckTarget(const std::filesystem::path& file, const SyncRequest& request, Diagnosis diagnosis);
Sync::Json Target(Database& db, const std::string& name, bool internal = false);
std::vector<SyncRequest> DueEvents(Database& db);
void CompleteEvent(Database& db, const SyncRequest& item, const Result<Json>& result);
std::vector<SyncRequest> DueRetries(Database& db, const std::vector<std::string>& names,
                                    const SyncRequest& request, bool automatic);
} // namespace atri::sync
