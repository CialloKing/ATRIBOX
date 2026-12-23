#pragma once
#include "sync/catalog.hpp"

namespace atri::sync
{
using GameSources = std::map<std::string, std::filesystem::path>;
std::string ProtectedFile(const save::Scope& scope, const save::Root& rules, const std::string& name);
std::uint64_t GameSize(const save::Scope& scope, const std::filesystem::path& profile);
GameSources SelectGameFiles(const save::Scope& scope, const std::filesystem::path& profile,
                            const Json* target, const SyncRequest& request, Json& revision, Json& result,
                            bool allowMissing = false);
Json ExportGame(TransferStore& store, const Catalog& catalog, const std::filesystem::path& profile,
                const Json& target, const SyncRequest& request);
Json RestoreGame(Database& db, TransferStore& store, const Catalog& catalog, const Json& target,
                 const SyncRequest& request);
} // namespace atri::sync
