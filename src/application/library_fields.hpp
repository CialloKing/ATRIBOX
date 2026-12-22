#pragma once
#include "sync/library.hpp"

namespace atri::sync
{
struct LocalLibrary
{
    std::int64_t revision = 0;
    Records values;
    FieldHeads heads;
};

bool Selected(const LibrarySync& request, const std::string& field);
void ValidateField(const std::string& field, const Json& value);
std::int64_t Revision(Database& db, const std::string& game);
LocalLibrary ReadLocal(Database& db, const LibrarySync& request, const std::string& remote);
void CheckIdentities(Database& db, const std::string& game, const Records& changes);
void ApplyFields(Database& db, const std::string& game, bool create, const Records& changes);
} // namespace atri::sync
