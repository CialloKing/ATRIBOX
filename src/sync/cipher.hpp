#pragma once
#include "sync/storage.hpp"

namespace atri::sync
{
bool Encrypted(std::string_view policy, std::string_view modules);
bool KeyMaterial(std::string_view bytes);
Error UnlockError(int status, const char* code, const char* reason);
class Cipher
{
  public:
    explicit Cipher(const Json& options, const std::string& modules = "all");
    ~Cipher();
    Cipher(const Cipher&) = delete;
    Cipher& operator=(const Cipher&) = delete;

    bool Enabled(const std::string& domain) const;
    std::string Identity(const std::string& repository, const std::string& scope) const;
    std::string Encode(const std::string& domain, const std::string& context, const std::string& data) const;
    std::string Decode(const std::string& domain, const std::string& context, const std::string& data) const;

  private:
    std::string key_, policy_;
};
} // namespace atri::sync
