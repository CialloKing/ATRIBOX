#pragma once
#include "application/sync.hpp"
#include <memory>
#include <set>

namespace atri::sync
{
using Names = std::set<std::string>;
using Json = Sync::Json;
inline constexpr std::size_t maxObject = 32 * 1024 * 1024;
void CheckPolicy(const std::string& direction, const std::string& scope, const std::string& trigger);
bool ValidEncryption(const std::string& mode, bool git);
std::string Location(const std::filesystem::path& database, const std::string& url,
                     const RemoteOptions& options, Json& settings);
struct Traffic
{
    std::int64_t uploaded = 0, downloaded = 0;
    bool measured = true;
};

std::string ReadFileBytes(const std::filesystem::path& path, std::size_t limit = maxObject,
                          Traffic* traffic = nullptr);
void WriteNew(const std::filesystem::path& path, std::string_view bytes, Traffic* traffic = nullptr);

class Storage
{
  public:
    virtual ~Storage() = default;
    Traffic* traffic = nullptr;
    virtual Names List() = 0;
    virtual std::string Read(const std::string& name) = 0;
    virtual void Write(const std::string& name, const std::string& bytes) = 0;
};
std::unique_ptr<Storage> OpenStorage(const Json& target);
} // namespace atri::sync
