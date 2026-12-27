#pragma once

#include "core/export.hpp"

#include "application/library.hpp"
#include "application/removal.hpp"

#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <functional>
#include <stop_token>
#endif

namespace atri
{
struct RestoreRequest
{
    std::string installation;
    std::string snapshot;
    std::string plan;
    std::string recovery;
    bool preview = false;
    bool confirmed = false;
    bool allowSteam = false;
};

class Saves
{
  public:
    using Json = nlohmann::json;
    ATRIBOX_API explicit Saves(std::filesystem::path database);
    ATRIBOX_API Result<Json> Rules(const std::string& installation, bool detect = false) const;
    ATRIBOX_API Result<Json> Observe(const std::string& installation, const Json& baseline = nullptr) const;
#ifdef _WIN32
    ATRIBOX_API Result<Json> MonitorPlan(const std::string& installation, std::int64_t revision) const;
    // 已有规则或属于 Steam 安装时，自动模式在申请授权前返回空任务。手动监控仍可用。
    using ProcessMonitor = std::function<Result<Json>(std::stop_token, const std::function<void()>&)>;
    ATRIBOX_API Result<ProcessMonitor> RequestMonitor(const std::string& installation, std::int64_t revision,
                                                      bool automatic) const;
    // 空目录列表要求进程写入证据。只有用户明确选定目录，才允许按运行时段收集目录变化。
    ATRIBOX_API Result<Json> Monitor(const std::string& installation, std::int64_t revision,
                                     const std::vector<std::filesystem::path>& folders, std::stop_token stop,
                                     const std::function<void()>& ready) const;
#endif
    ATRIBOX_API Result<Json> ExportRules(const std::string& installation) const;
    ATRIBOX_API Result<Json> PreviewBackup(const std::string& installation) const;
    ATRIBOX_API Result<Json> Backup(const std::string& installation, const std::string& name = "",
                                    std::int64_t automaticEvent = 0) const;
    ATRIBOX_API Result<Json> List(const std::string& installation) const;
    ATRIBOX_API Result<Json> Compare(const std::string& installation, const std::string& from,
                                     const std::string& to) const;
    ATRIBOX_API Result<Json> Edit(const std::string& snapshot, std::int64_t revision,
                                  const Json& changes) const;
    ATRIBOX_API Result<Json> Remove(const std::string& snapshot, std::int64_t revision,
                                    Removal request) const;
    ATRIBOX_API Result<Json> Export(const std::string& snapshot,
                                    const std::filesystem::path& directory) const;
    ATRIBOX_API Result<Json> Restore(const RestoreRequest& request) const;
    ATRIBOX_API Result<Json> Configure(const std::string& installation, const Json& rules,
                                       std::int64_t gameRevision, bool preview, bool confirmed,
                                       bool listFiles = false) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
