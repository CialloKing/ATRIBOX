#pragma once
#include "sync/storage.hpp"

namespace atri::sync
{
bool KeyMaterial(std::string_view bytes);
class Cipher
{
  public:
    explicit Cipher(const Json& options);
    ~Cipher();
    Cipher(const Cipher&) = delete;
    Cipher& operator=(const Cipher&) = delete;

    std::string Identity(const std::string& repository) const;
    std::string Encode(const std::string& domain, const std::string& context, const std::string& data) const;
    std::string Decode(const std::string& domain, const std::string& context, const std::string& data) const;

  private:
    std::string key_, policy_;
    bool Enabled(const std::string& domain) const;
};
} // namespace atri::sync
