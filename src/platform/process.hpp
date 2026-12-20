#pragma once
#include "application/sessions.hpp"

namespace atri
{
#ifdef _WIN32
Result<ProcessGroups> RunningPrograms(const Targets& targets);
std::int64_t AwakeMilliseconds();
#endif
} // namespace atri
