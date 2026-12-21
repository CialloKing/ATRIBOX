#pragma once

#include "core/result.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>

namespace atri
{
class DatabaseBackups
{
  public:
    using Json = nlohmann::json;
    explicit DatabaseBackups(std::filesystem::path file);
    Result<bool> Check() const;
    Result<Json> List() const;
    Result<Json> Create(bool beforeUpgrade = false) const;
    Result<Json> Restore(const std::string& id, const std::filesystem::path& directory, bool preview,
                         bool confirmed) const;

  private:
    std::filesystem::path file_;
};

class Database;
namespace storage
{
void MaintainBackups(const std::filesystem::path& file, Database& db);
}
} // namespace atri
