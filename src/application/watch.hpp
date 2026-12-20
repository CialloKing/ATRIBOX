#pragma once

#include "application/discovery.hpp"

#include <stop_token>

namespace atri
{
void WatchFolders(std::stop_token stop, const Library& library);
} // namespace atri
