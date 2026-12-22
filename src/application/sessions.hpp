#pragma once

#include "core/export.hpp"

#include "application/removal.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace atri
{
struct Session
{
    std::string id;
    std::string game_id;
    std::string edition_id;
    std::string device_id;
    std::string started_at;
    std::string checked_at;
    std::int64_t seconds;
    std::string state;
    std::int64_t revision;
    std::string installation_id;
};

struct TrackTarget
{
    std::string game_id;
    std::string edition_id;
    std::string installation_id;
    std::string executable;
};

using Sessions = std::vector<Session>;
using Targets = std::vector<TrackTarget>;
// 一个版本可以同时运行多个进程。进程标识由 PID 与系统记录的创建时刻组成。
using ActiveInstallations = std::map<std::string, std::string>;
using ProcessGroups = std::map<std::string, std::set<std::string>>;

class Database;
namespace storage
{
Targets ReadPrograms(Database& db, const std::string& installation = "");
}

class Playtime
{
  public:
    ATRIBOX_API explicit Playtime(std::filesystem::path database);
    ATRIBOX_API Result<Targets> Programs() const;
    ATRIBOX_API Result<Targets> SetPrograms(const std::string& game, const std::string& installation,
                                            const std::vector<std::filesystem::path>& programs,
                                            std::int64_t revision) const;
    ATRIBOX_API Result<Sessions> List(const std::string& game = "") const;
    ATRIBOX_API Result<Session> Edit(const std::string& id, std::int64_t revision,
                                     std::int64_t seconds) const;
    ATRIBOX_API Result<Session> Remove(const std::string& id, std::int64_t revision, Removal request) const;

    // 仅由持有当前档案监控权的后台调用。awakeMs 排除休眠，observed 只定位日历日期。
    ATRIBOX_API Result<bool> Sample(
        const ProcessGroups& groups, std::int64_t awakeMs, bool flush = false,
        const ActiveInstallations& active = ActiveInstallations(),
        std::chrono::system_clock::time_point observed = std::chrono::system_clock::now());

  private:
    std::filesystem::path file_;
    ProcessGroups previous_;
    std::int64_t last_ = -1;
    std::int64_t observedTick_ = -1, observedUtc_ = 0;
};
} // namespace atri
