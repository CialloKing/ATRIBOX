#pragma once
#include "application/sync_internal.hpp"

namespace atri::sync
{
struct Selection
{
    save::Scope scope;
    bool sessions = false, saves = false;
    bool upload = false, download = false, automatic = false;
    Index tickets;
    std::string error;
    std::string trigger;
    std::string remoteEdition;
    Json result;
    Mapping mapping;
    bool changed = false;
    bool imported = false;
    bool newWork = false;
    std::string Modules() const;
};
using SelectionList = std::vector<Selection>;
SelectionList Select(Database& db, Json& target, const SyncRequest& request,
                     std::map<std::string, save::ScopeLock>& locks);
void Finish(Database& db, const Json& target, const SelectionList& items, const SyncRequest& request,
            const Error* failure = nullptr);
std::string ReviewRecords(Database& db, const Json& target, const SelectionList& items,
                          const SyncRequest& request, const Json& remote);
} // namespace atri::sync
