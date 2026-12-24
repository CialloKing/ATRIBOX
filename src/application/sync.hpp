#pragma once

#include "core/export.hpp"
#include "core/result.hpp"
#include <filesystem>
#include <map>
#include <nlohmann/json.hpp>
#include <vector>

namespace atri
{
struct ScheduleOptions
{
    std::string changes, startup, shutdown, interval, gameExit;
    int minutes = -1;
};

struct RemoteOptions
{
    std::string kind = "git";
    std::string region = "us-east-1";
    std::string hostKey;
    std::string credential;
    std::string direction = "both";
    std::string scope = "both";
    std::string trigger = "normal";
    ScheduleOptions schedule;
    std::string encrypt = "none";
    std::string keyFile;
    int limitKiB = 0;
};

struct RemotePolicy
{
    // 只修改明确指定的项，切换触发方式不能放宽原有方向和内容授权。
    std::string direction;
    std::string scope;
    std::string trigger;
    ScheduleOptions schedule;
    int keep = 0;
    std::string expectedPolicy;
};

struct RouteChange
{
    std::string remote;
    std::vector<std::string> games;
    std::string collection;
    std::vector<std::string> exclude;
    std::string direction, scope, trigger;
    bool preview = false;
    bool confirmed = false;
    std::string expectedState;
};

struct LibrarySync
{
    std::string remote;
    std::string game;
    std::string collection;
    std::vector<std::string> exclude;
    bool metadata = false;
    bool personal = false;
    bool cover = false;
    bool screenshots = false;
    bool preview = false;
    bool confirmed = false;
    std::string expectedState;
    std::map<std::string, std::string> choices;
};

struct SyncRequest
{
    std::string remote;
    std::string installation;
    std::string modules;
    std::string selection;
    std::vector<std::string> games;
    std::string collection;
    std::string edition;
    // 后台在目标锁内复核队列，避免重放已由其他入口完成的任务。
    std::string event, eventTicket;
    std::map<std::string, std::string> tickets;
    bool automatic = false;
    bool checkOnly = false;
    std::string remoteEdition;
    std::string remoteGame;
    std::string mergeSource;
    std::string undoMerge;
    std::string tag;
    bool preview = false;
    bool confirmed = false;
    bool pushGame = false;
    bool restoreGame = false;
    bool pruneGame = false;
    bool importWork = false;
    bool progress = false;
    bool clean = false;
    int keep = 0;
    std::string gameBatch;
    std::string expectedState;
    std::string expectedTarget;
    std::string expectedPolicy;
    std::int64_t privateRevision = 0;
    std::vector<std::string> exclude;
    std::filesystem::path output;
};

struct SyncSummary
{
    std::string sessions, saves;
};
using SyncSummaries = std::map<std::string, SyncSummary>;

class Sync
{
  public:
    using Json = nlohmann::json;
    ATRIBOX_API explicit Sync(std::filesystem::path database);
    ATRIBOX_API Result<Json> Add(const std::string& name, const std::string& url, int keep, bool confirmed,
                                 const RemoteOptions& options = RemoteOptions()) const;
    ATRIBOX_API static Result<Json> Key(const std::filesystem::path& output,
                                        const std::filesystem::path& recovery,
                                        const std::filesystem::path& source, bool confirmed);
    ATRIBOX_API Result<Json> List() const;
    ATRIBOX_API Result<bool> Schedule(const std::string& event) const;
    ATRIBOX_API Result<Json> Status(const std::string& remote = "") const;
    ATRIBOX_API Result<Json> Status(const std::string& remote, const std::string& game) const;
    // 列表传入当前命中的作品。空集合不表示请求整个游戏库。
    ATRIBOX_API Result<SyncSummaries> Summaries(const std::vector<std::string>& games) const;
    ATRIBOX_API Result<Json> ProgressTargets(const std::string& installation) const;
    ATRIBOX_API Result<Json> Configure(const std::string& name, const RemotePolicy& policy,
                                       bool confirmed) const;
    ATRIBOX_API Result<Json> Route(const RouteChange& request) const;
    ATRIBOX_API Result<Json> Remove(const std::string& name, bool confirmed) const;
    ATRIBOX_API Result<Json> Inspect(const std::string& name) const;
    ATRIBOX_API Result<Json> Exchange(const LibrarySync& request) const;
    ATRIBOX_API Result<Json> LibraryItems(const std::string& name) const;
    ATRIBOX_API Result<Json> Batch(const std::vector<std::string>& names, const SyncRequest& request,
                                   bool retry) const;
    ATRIBOX_API Result<Json> Run(const SyncRequest& request) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
