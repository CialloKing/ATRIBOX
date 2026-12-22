#pragma once

#include "core/export.hpp"

#include "application/library.hpp"

#include <functional>
#include <nlohmann/json.hpp>

namespace atri::automation
{
using Json = nlohmann::json;
using Handler = std::function<Json(const Json&)>;

struct Identity
{
    std::string actor;
    std::string source;
    Json scope;
    ATRIBOX_API bool Owner() const;
    ATRIBOX_API bool Allows(const Json& spec) const;
};

struct Request
{
    std::string operation;
    Json arguments = Json::object();
    std::string requestId;
    std::string key;
    std::string approval;
    std::string task;
};

// 身份只来自宿主传入的凭据。请求不能选择档案、调用方或授权策略。
ATRIBOX_API Identity Identify(const Library& library, const std::string& source, const std::string& token);
ATRIBOX_API Json Manage(const Library& library, const Identity& user, const Json& catalog,
                        const Request& request);
ATRIBOX_API Json Execute(const Library& library, const Identity& user, const Json& spec,
                         const Request& request, const Handler& handler);
ATRIBOX_API Json Diagnose(const Library& library, const std::string& game, bool full,
                          const std::string& remote, const std::string& expectedTarget = "");
ATRIBOX_API Json Events(const Library& library, const Identity& user, std::int64_t after,
                        const std::string& kind);
} // namespace atri::automation
