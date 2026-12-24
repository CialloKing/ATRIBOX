#pragma once

#include "sync/cipher.hpp"
#include "sync/records.hpp"

namespace atri::sync
{
struct TransferActivity
{
    Traffic bytes;
    Names games;
    int retries = 0;
};

class TransferStore
{
  public:
    TransferStore(const std::filesystem::path& profile, const Json& target, bool preview,
                  TransferActivity* activity = nullptr, const std::string& modules = "all");
    void Initialize();
    Json Manifest(const std::string& marker);
    std::string Publish(const std::string& domain, Json document);
    Json Upload(const std::string& domain, const std::filesystem::path& source);
    Json UploadBytes(const std::string& domain, std::string_view bytes);
    void ValidateFile(const std::string& domain, const Json& file, Diagnosis diagnosis);
    void Download(const std::string& domain, const Json& file, const std::filesystem::path& destination);
    Json Counts() const;

    std::string repository;
    Names markers; // 已确认的根标识与完成标志共同构成不可回退的基线。
    bool fresh = false;

  private:
    bool preview_;
    TransferActivity* activity_;
    std::unique_ptr<Storage> store_;
    Names names_;
    Cipher cipher_;
    std::string policy_;
    std::filesystem::path cache_;
    Index known_;
    std::uint64_t sent_ = 0, received_ = 0, reused_ = 0, uploaded_ = 0, downloaded_ = 0;
    std::uint64_t uploadBytes_ = 0;
    std::string Header() const;
    std::string Fetch(const std::string& name, const std::string& id, bool cache);
    std::string ReadPart(const std::string& domain, const Json& part, bool cache);
    void Put(const std::string& name, const std::string& bytes);
    Json Block(const std::string& domain, std::string_view bytes);
};
} // namespace atri::sync
