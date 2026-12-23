#pragma once

#include "application/bangumi.hpp"
#include "database/database.hpp"

#include <map>
#include <set>

namespace atri::bangumi
{
struct Link
{
    std::int64_t id = 0;
    std::string generation;
    std::set<std::string> fields;
    bool operator==(const Link&) const = default;
};

struct Session
{
    std::int64_t id;
    std::string username;
    std::vector<std::string> headers;
};

using Entries = std::map<std::string, Json>;

Link Current(Database& db);
void CheckLink(Database& db, const Link& link);
Session Verify(const Link& link);
void CheckStop(std::stop_token stop);
Entries Fetch(Database& db, const Link& link, const Session& session, std::stop_token stop);
Json FetchEntry(const Session& session, const std::string& subject);
void Patch(const Session& session, const std::string& subject, const Json& values);
} // namespace atri::bangumi
