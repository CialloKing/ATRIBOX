#pragma once

#include "core/export.hpp"

#include "application/library.hpp"
#include "application/removal.hpp"

#include <nlohmann/json.hpp>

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
