#pragma once

#include "application/automation.hpp"
#include "database/database.hpp"

namespace atri::automation
{
bool Delegated();
[[noreturn]] void Deny();
void CheckScope(const Library& library, const Identity& user, const Request& request);
void Filter(const Identity& user, const std::string& op, Json& data);
Json Approved(const Library& library, const Identity& user, const Request& request, const Handler& handler);
Json History(Database& db, const Identity& user);
Json Undo(Database& db, const std::string& id);
Json Previous(Database& db, const Request& request);
void Audit(Database& db, const Identity& user, const Request& request, const std::string& outcome,
           const Json& result = nullptr, const Json& previous = nullptr);
} // namespace atri::automation
