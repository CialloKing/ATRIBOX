#pragma once
#include "sync/catalog.hpp"

namespace atri::sync
{
using GameSources = std::map<std::string, std::filesystem::path>;
std::uint64_t GameSize(const save::Scope& scope, const std::filesystem::path& profile);
GameSources SelectGameFiles(const save::Scope& scope, const std::filesystem::path& profile,
                            const Json& target, const SyncRequest& request, Json& revision, Json& result);
Json ExportGame(TransferStore& store, const Catalog& catalog, const std::filesystem::path& profile,
                const Json& target, const SyncRequest& request);
} // namespace atri::sync
