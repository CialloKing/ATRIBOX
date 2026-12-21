#pragma once
#include "application/sessions.hpp"

namespace atri
{
#ifdef _WIN32
Result<ProcessGroups> RunningPrograms(const Targets& targets, bool strict = false,
                                      std::set<std::string>* installations = nullptr);
bool ActivateGameWindow(const std::set<std::string>& identities);
std::int64_t AwakeMilliseconds();
#endif
} // namespace atri
