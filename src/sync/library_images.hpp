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
    bool PrepareMissing(const std::string& png);
    void Apply(Transaction& tx);

  private:
    std::filesystem::path path_, staged_;
    std::string original_;
    Records files_;
};

class LibraryScreenshots
{
  public:
    explicit LibraryScreenshots(const std::filesystem::path& profile) : directory_(profile / "screenshots")
    {
    }
    Names Missing(const Records& values) const;
    void Add(TransferStore& store, const Json& batch, const std::string& field);
    void Repair(LibraryPlan& plan, const Records& values, const Names& missing) const;
    void Upload(TransferStore& store, const LibraryPlan& plan, Json& batch) const;
    void Download(TransferStore& store, const LibraryPlan& plan);
    void Apply(LibraryCover& cover, Transaction& tx);
    ~LibraryScreenshots();
    LibraryScreenshots(const LibraryScreenshots&) = delete;
    LibraryScreenshots& operator=(const LibraryScreenshots&) = delete;

  private:
    struct Pending
    {
        std::filesystem::path temporary, target;
        bool published = false;
    };
    std::filesystem::path directory_;
    Records files_;
    std::vector<Pending> pending_;
};
} // namespace atri::sync
