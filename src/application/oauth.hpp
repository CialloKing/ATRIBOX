#pragma once

#include "application/accounts.hpp"

#include <cstdint>
#include <stop_token>
#include <vector>

namespace atri::oauth
{
enum class Site
{
    NextMoe,
    Hikarinagi
};

struct Client
{
    const char* key;
    const char* portal;
    const char* path;
    std::uint16_t port;
    const char* scopes;
};

struct Login
{
    Site site;
    std::string client;
    std::string redirect;
    std::string state;
    std::string verifier;
    std::string url;
};

ATRIBOX_API Client Describe(Site site);
// 只返回公开的客户端标识。读取状态不会刷新凭据或向桌面暴露令牌。
ATRIBOX_API Result<std::string> SignedInClient(Site site);
ATRIBOX_API Result<Login> Begin(Site site, const std::string& client, std::uint16_t port);
ATRIBOX_API Result<bool> Complete(const Login& login, const std::string& state, const std::string& code,
                                  std::stop_token stop);
ATRIBOX_API Result<accounts::AccountInfo> Check(Site site);
ATRIBOX_API Result<bool> Logout(Site site);

// 仅限核心库内指定站点的 API。没有登录时返回空列表，保留公开查询。
std::vector<std::string> Headers(Site site);
} // namespace atri::oauth
