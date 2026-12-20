#pragma once

#include "application/automation.hpp"

namespace atri::automation
{
using StartTask = std::function<void(const std::string&)>;

Json Submit(const Library& library, const Identity& user, const Json& requests, const std::string& key,
            const StartTask& start);
Json Task(const Library& library, const Identity& user, const std::string& operation, const std::string& id,
          const StartTask& start);
void Work(const Library& library, const Identity& user, const std::string& id, const Handler& execute);
} // namespace atri::automation
