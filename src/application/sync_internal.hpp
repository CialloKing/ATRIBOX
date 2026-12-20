#pragma once

#include "application/sync.hpp"
#include "database/database.hpp"

namespace atri::sync
{
Sync::Json Target(Database& db, const std::string& name);
} // namespace atri::sync
