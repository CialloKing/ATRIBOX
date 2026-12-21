#pragma once

#include "application/library.hpp"

namespace atri
{
struct Collection
{
    std::string id;
    std::string name;
    std::vector<std::string> games;
    bool Contains(const std::string& game) const;
    Games Select(Games visible, bool keepSearchOrder = false) const;
};

using CollectionList = std::vector<Collection>;

class Collections
{
  public:
    explicit Collections(std::filesystem::path file) : file_(std::move(file))
    {
    }
    Result<CollectionList> List(const std::string& game = "") const;
    Result<std::string> Save(const std::string& id, const std::string& name) const;
    Result<bool> Remove(const std::string& id) const;
    Result<bool> SetMember(const std::string& id, const std::string& game, bool member,
                           std::optional<std::int64_t> revision = std::nullopt) const;
    Result<bool> Move(const std::string& id, const std::string& game, const std::string& before) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
