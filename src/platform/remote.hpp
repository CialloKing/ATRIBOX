#pragma once

#include "sync/storage.hpp"

namespace atri::sync
{
std::unique_ptr<Storage> OpenNetwork(const Json& target);
std::string Secret(const std::string& credential, const std::string& field);
} // namespace atri::sync
