#pragma once

#include "core/result.hpp"

#include <string>
#include <vector>

namespace atri
{
bool CurlReady();
enum class JsonMethod
{
    Post,
    Patch
};
// 调用者构造受控 URL。空请求体表示 GET，非空默认 JSON POST。
Result<std::string> PublicRequest(const std::string& url, const std::string& body = "",
                                  const std::vector<std::string>& extraHeaders = std::vector<std::string>(),
                                  JsonMethod method = JsonMethod::Post);
std::string EncodeQuery(const std::string& value);
} // namespace atri
