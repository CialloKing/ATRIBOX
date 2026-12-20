#pragma once

#include "application/save_internal.hpp"
#include "application/sync.hpp"
#include "sync/records.hpp"

namespace atri::sync
{
Mapping Bind(const save::Scope& scope, const Json& target, const SyncRequest& request);
void Pin(Database& db, const Json& target, const Mapping& mapping, const Main& main);
Sync::Json Target(Database& db, const std::string& name);
} // namespace atri::sync
