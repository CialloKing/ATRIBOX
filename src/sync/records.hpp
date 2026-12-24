#pragma once

#include "database/database.hpp"
#include "sync/repository.hpp"

#include <nlohmann/json.hpp>

namespace atri::sync
{
class Cipher;
using Json = nlohmann::json;
using Records = std::map<std::string, Json>;

enum class Diagnosis
{
    None,
    Identity,
    Quick,
    Full
};

struct Mapping
{
    std::string game;
    std::string edition;
    std::string remoteGame;
    std::string remoteEdition;
};

struct Main
{
    std::string repository;
    Json header = Json::object();
    Index editions;
    Records identities;
    Records releases;
    Records sessions;
    Json deleted = Json::object();
    Records merges;
    Index canonical;
    Index original;
    std::string root;
};

bool Timestamp(const std::string& text);
void ValidateSession(const Json& record);
bool MergeDeletion(Json& deleted, const std::string& id, const Json& marker);
Main ReadMain(const Repository& git, const Index& refs, const Cipher& cipher,
              const std::string& modules = "both");
void WriteMain(const Repository& git, const Index& refs, const Main& main, const Cipher& cipher,
               Index& changes, const std::string& modules = "both");
bool CanForward(const Json& target, const Mapping& mapping, const std::string& source, const char* type);
Records LocalSessions(Database& db, const Mapping& mapping, const Json* destination);
void MergeSessions(Records& into, const Records& from, Records* changes = nullptr);
void SaveSessions(Database& db, const Mapping& mapping, const Records& records, const std::string& source);
} // namespace atri::sync
