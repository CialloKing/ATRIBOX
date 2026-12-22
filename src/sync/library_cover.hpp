#pragma once
#include "sync/library.hpp"

namespace atri::sync
{
class LibraryCover
{
  public:
    LibraryCover(const std::filesystem::path& profile, const std::string& game, bool selected);
    LibraryCover(const LibraryCover&) = delete;
    LibraryCover& operator=(const LibraryCover&) = delete;
    ~LibraryCover();

    void Read(Records& fields) const;
    void Add(TransferStore& store, const Json& batch);
    void Prepare(TransferStore& store, const LibraryPlan& plan, bool preview, Json& batch);
    void Apply(Transaction& tx);

  private:
    std::filesystem::path path_, staged_;
    std::string original_;
    Records files_;
};
} // namespace atri::sync
