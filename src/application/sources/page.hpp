#pragma once

#include "provider.hpp"

#include <string_view>

namespace atri::sources
{
std::string_view Between(std::string_view page, std::string_view start, std::string_view end);

std::string_view TakeElement(std::string_view& page, std::string_view start, std::string_view end);

// Nuxt 的服务端渲染数据是一张引用表，可能有环。仅沿已知字段取值，不执行页面脚本。
class NuxtData
{
  public:
    explicit NuxtData(std::string_view page);
    const Json& Find(const char* first, const char* second) const;
    const Json& Resolve(const Json& ref) const;
    const Json& Get(const Json& item, const char* key) const;
    std::string Text(const Json& item, const char* key) const;

  private:
    Json rows_;
};
} // namespace atri::sources
