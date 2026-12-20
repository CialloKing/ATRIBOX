#pragma once
#include "sync/catalog.hpp"

namespace atri::sync
{
Json GameFiles(TransferStore& store, const save::Scope& scope, const std::filesystem::path& profile,
               const Json& target, const std::vector<std::string>& exclude);
Json ExportGame(TransferStore& store, const Catalog& catalog, const std::filesystem::path& profile,
                const Json& target, const SyncRequest& request);
} // namespace atri::sync
