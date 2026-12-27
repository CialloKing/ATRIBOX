#pragma once

#include "application/saves.hpp"
#include "application/store.hpp"
#include "core/content.hpp"
#include "core/path.hpp"

namespace atri::save
{
namespace fs = std::filesystem;
using Json = Saves::Json;

struct Root
{
    std::string id;
    std::string kind;
    fs::path location;
    std::vector<std::string> exclude;
};

struct Scope
{
    std::string game;
    std::string edition;
    std::string installation;
    std::string steam;
    fs::path executable;
    std::string gameStatus;
    std::int64_t gameRevision = 0;
    std::int64_t revision = 0;
    Json definition;
    std::vector<Root> roots;
    std::vector<std::string> compatible;
};

Scope Load(Database& db, const fs::path& file, const std::string& installation, bool required = true);
fs::path BasePath(const Scope& scope, const std::string& name);
void Resolve(Scope& scope, const fs::path& file);
Json Describe(const Scope& scope);
Json Candidates(Database& db, const Scope& scope);

class ScopeLock
{
  public:
    ScopeLock(const fs::path& file, const std::string& edition);
    ~ScopeLock();
    ScopeLock(const ScopeLock&) = delete;
    ScopeLock& operator=(const ScopeLock&) = delete;

  private:
#ifdef _WIN32
    void* lock_ = nullptr;
#else
    int lock_ = -1;
#endif
};

class Objects
{
  public:
    explicit Objects(const fs::path& database);
    fs::path Path(const std::string& digest) const;
    fs::path Verify(const Json& entry) const;
    Json Put(const fs::path& path, bool store) const;
    Json PutBytes(const std::string& bytes, bool store) const;

  private:
    fs::path folder_;
};

bool Contains(const fs::path& parent, fs::path child);
bool Excluded(const Root& root, const std::string& relative);
std::int64_t FileTimeTicks(fs::file_time_type time);
Json Capture(const Objects& objects, const Scope& scope, bool store, bool timestamps = false,
             Json* selection = nullptr);
Json Selection(const Objects& objects, const Scope& scope);
Json Layout(const Scope& scope);
bool CanReadSnapshot(const Scope& scope, const Json& snapshot);
Json Snapshot(Database& db, const std::string& id);
Json Changes(const Json& from, const Json& to);
Json ExpiringSnapshots(Database& db, const Scope& scope, const std::string& next);
Json Record(Database& db, const Scope& scope, const Json& files, const std::string& kind,
            const std::string& name);
std::string CurrentSnapshot(Database& db, const std::string& edition);
void SetHead(Database& db, const std::string& edition, const std::string& id);
void Guard(Database& db, const std::string& edition);
void CheckStopped(Database& db, const Scope& scope);
Json RestoreReview(const Scope& scope, const std::string& head, const Json& current, const Json& desired,
                   const std::string& recovery = "");

template <class Operation> Result<Json> Apply(const fs::path& file, Access access, Operation operation)
{
    try
    {
        return storage::Invoke(file, access, operation);
    }
    catch (const Json::exception&)
    {
        return Error(11, "INVALID_DOCUMENT", "存档规则或清单格式无效，请检查版本和字段类型");
    }
}
} // namespace atri::save
