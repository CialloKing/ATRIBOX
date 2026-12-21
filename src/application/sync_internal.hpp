#pragma once

#include "application/save_internal.hpp"
#include "application/sync.hpp"
#include "sync/records.hpp"

namespace atri::sync
{
Json VisibleArchive(Database& db, Json summary, const std::string& edition);
std::string ReviewState(Database& db, const save::Scope& scope, const Json& target,
                        const SyncRequest& request, const Json& remote);
Mapping Bind(const save::Scope& scope, const Json& target, const SyncRequest& request);
void Match(Database& db, const Json& target, Mapping& mapping, const Main& main, bool upload);
void Pin(Database& db, const Json& target, const Mapping& mapping, const Main& main);
Json StandardTarget(Database& db, const std::filesystem::path& file, const Json& target,
                    const SyncRequest& request, bool inspect);
Sync::Json Target(Database& db, const std::string& name, bool internal = false);
} // namespace atri::sync
