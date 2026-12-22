#pragma once

#include "core/export.hpp"

#include "application/automation.hpp"

namespace atri::automation
{
using StartTask = std::function<void(const std::string&)>;

ATRIBOX_API Json Submit(const Library& library, const Identity& user, const Json& requests,
                        const std::string& key, const StartTask& start);
ATRIBOX_API Json Task(const Library& library, const Identity& user, const std::string& operation,
                      const std::string& id, const StartTask& start);
ATRIBOX_API void Work(const Library& library, const Identity& user, const std::string& id,
                      const Handler& execute);
} // namespace atri::automation
