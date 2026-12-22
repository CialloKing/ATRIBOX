#pragma once

#include "core/export.hpp"

#include "application/library.hpp"
#include <nlohmann/json.hpp>

namespace atri
{
#ifdef _WIN32
enum class PresetChange
{
    Trust,
    Revoke,
    SetDefault,
    Remove
};

class LaunchPresets
{
  public:
    using Json = nlohmann::json;
    LaunchPresets(const Library& library, std::string installation)
        : file_(library.File()), installation_(std::move(installation))
    {
    }

    ATRIBOX_API Result<Json> List() const;
    ATRIBOX_API Result<Json> Show(const std::string& id) const;
    ATRIBOX_API Result<Json> Import(const Json& definition, std::int64_t revision,
                                    const std::string& replace = "") const;
    ATRIBOX_API Result<Json> Change(PresetChange action, const std::string& id, std::int64_t revision,
                                    const std::string& review = "") const;

  private:
    std::filesystem::path file_;
    std::string installation_;
};
#endif
} // namespace atri
