#pragma once

#include "application/library.hpp"

#include <nlohmann/json.hpp>

namespace atri
{
class Saves
{
  public:
    using Json = nlohmann::json;
    explicit Saves(std::filesystem::path database);
    Result<Json> Rules(const std::string& installation, bool detect = false) const;
    Result<Json> Configure(const std::string& installation, const Json& rules, std::int64_t gameRevision,
                           bool preview, bool confirmed) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
