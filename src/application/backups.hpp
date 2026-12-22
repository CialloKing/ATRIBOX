#pragma once

#include "core/export.hpp"

#include "core/result.hpp"

#include <filesystem>
#include <nlohmann/json.hpp>

namespace atri
{
class DatabaseBackups
{
  public:
    using Json = nlohmann::json;
    ATRIBOX_API explicit DatabaseBackups(std::filesystem::path file);
    ATRIBOX_API Result<bool> Check() const;
    ATRIBOX_API Result<Json> List() const;
    ATRIBOX_API Result<Json> Create(bool beforeUpgrade = false) const;
    ATRIBOX_API Result<Json> Restore(const std::string& id, const std::filesystem::path& directory,
                                     bool preview, bool confirmed) const;

  private:
    std::filesystem::path file_;
};

class Database;
namespace storage
{
void MaintainBackups(const std::filesystem::path& file, Database& db);
}
} // namespace atri
