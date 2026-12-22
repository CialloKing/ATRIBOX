#pragma once

#include "core/export.hpp"

#include "application/library.hpp"

namespace atri
{
struct Collection
{
    std::string id;
    std::string name;
    std::vector<std::string> games;
    ATRIBOX_API bool Contains(const std::string& game) const;
    ATRIBOX_API Games Select(Games visible, bool keepSearchOrder = false) const;
};

using CollectionList = std::vector<Collection>;

class Collections
{
  public:
    explicit Collections(std::filesystem::path file) : file_(std::move(file))
    {
    }
    ATRIBOX_API Result<CollectionList> List(const std::string& game = "") const;
    ATRIBOX_API Result<std::string> Save(const std::string& id, const std::string& name) const;
    ATRIBOX_API Result<bool> Remove(const std::string& id) const;
    ATRIBOX_API Result<bool> SetMember(const std::string& id, const std::string& game, bool member,
                                       std::optional<std::int64_t> revision = std::nullopt) const;
    ATRIBOX_API Result<bool> Move(const std::string& id, const std::string& game,
                                  const std::string& before) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
