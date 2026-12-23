#pragma once

#include "sync/payload.hpp"
#include <functional>
#include <set>

namespace atri::sync
{
struct Archive
{
    std::string root;
    std::string indexBlob, indexDigest;
    Json retained = Json::object();
    Json expired = Json::object();
    Json deleted = Json::object();
    std::set<std::string> omitted;
    Json anomalies = Json::array();
    Records snapshots;
    Index trees;
    std::map<std::string, Sizes> sizes;
};

void AddTree(Archive& archive, GitSaves& saves, const std::string& id, const std::string& tree,
             bool verify = false);
Archive ReadArchive(GitSaves& saves, const Index& refs, const Main& main,
                    Diagnosis diagnosis = Diagnosis::None);
Json Statistics(const Archive& archive, const std::string& edition = "", const std::string& selected = "");
Json GitScopes(const Repository& git, const Index& refs, const Main& main, const Archive& archive,
               Json* games = nullptr);
Records LocalSnapshots(Database& db, const Mapping& mapping, const Json& target);
void ApplyDeletions(Archive& archive);
Json MergeRemovals(Database& db, const Mapping& mapping, Archive& archive, const Json* destination,
                   const std::string& selected);
void MergeSnapshots(const std::function<void(const std::string&, const Json&)>& add, const Mapping& mapping,
                    const Records& local, Archive& archive, int keep);
void Trim(Archive& archive, const std::string& edition, int keep, const std::set<std::string>& locked = {});
void WriteArchive(const GitSaves& saves, const Index& refs, const Main& main, const Archive& archive,
                  const std::string& edition, Index& changes);
void Download(GitSaves& saves, const save::Objects& objects, const Mapping& mapping, const Archive& archive,
              const std::string& tag);
void SaveSnapshots(Database& db, const Mapping& mapping, const Archive& archive, const std::string& tag,
                   const std::string& source);
void RecordSnapshotSync(Database& db, const std::string& remote, const std::string& edition,
                        const Archive& archive, const std::string& selected = "");
std::string Tag(const std::string& edition, const std::string& id);
bool ParseTag(std::string_view ref, std::string& edition, std::string& id);
} // namespace atri::sync
