#pragma once
#include "core/result.hpp"
#include <filesystem>
#include <nlohmann/json.hpp>

namespace atri
{
struct SyncRequest
{
    std::string remote;
    std::string installation;
    std::string remoteEdition;
    std::string tag;
    bool preview = false;
    bool confirmed = false;
};

class Sync
{
  public:
    using Json = nlohmann::json;
    explicit Sync(std::filesystem::path database);
    Result<Json> Add(const std::string& name, const std::string& url, int keep, bool confirmed) const;
    Result<Json> List() const;
    Result<Json> Remove(const std::string& name, bool confirmed) const;
    Result<Json> Inspect(const std::string& name) const;
    Result<Json> Run(const SyncRequest& request) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
