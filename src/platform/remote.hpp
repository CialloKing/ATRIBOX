#pragma once

#include "core/export.hpp"

#include "sync/storage.hpp"

namespace atri::sync
{
std::unique_ptr<Storage> OpenNetwork(const Json& target);
ATRIBOX_API std::string Secret(const std::string& credential, const std::string& field);
} // namespace atri::sync
