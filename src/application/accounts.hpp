#pragma once

#include "core/result.hpp"

namespace atri::accounts
{
enum class Service
{
    TouchGal,
    Bangumi
};

enum class Source
{
    Missing,
    Local,
    Environment
};

struct TokenStatus
{
    Source source;
    bool valid;
    std::string environment;
};

// 只检查本机配置。凭据由本机用户共用，与档案内的账号关联及写回授权分开管理。
ATRIBOX_API TokenStatus Status(Service service);
ATRIBOX_API Result<bool> Save(Service service, const std::string& token);
ATRIBOX_API Result<bool> Remove(Service service);
ATRIBOX_API Result<bool> CheckTouchGal();

// 仅核心库内的站点请求使用，不向界面或命令行导出。
std::string Authorization(Service service);
} // namespace atri::accounts
