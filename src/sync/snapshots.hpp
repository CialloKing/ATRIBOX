#pragma once

#include "sync/payload.hpp"

namespace atri::sync
{
struct Archive
{
    std::string root;
    Json retained = Json::object();
    Json expired = Json::object();
    Json anomalies = Json::array();
    Records snapshots;
    Index trees;
    std::map<std::string, Sizes> sizes;
};

Archive ReadArchive(const Repository& git, const Index& refs, const Main& main);
Json Statistics(const Archive& archive);
Records LocalSnapshots(Database& db, const Mapping& mapping);
void MergeSnapshots(const Repository& git, const save::Objects& objects, const Mapping& mapping,
                    const Records& local, Archive& archive, int keep);
void WriteArchive(const Repository& git, const Index& refs, const Main& main, const Archive& archive,
                  const Mapping& mapping, Index& changes);
void Download(const Repository& git, const save::Objects& objects, const Mapping& mapping,
              const Archive& archive, const std::string& tag);
void SaveSnapshots(Database& db, const Mapping& mapping, const Archive& archive, const std::string& tag);
std::string Tag(const std::string& edition, const std::string& id);
} // namespace atri::sync
