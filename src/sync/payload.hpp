#pragma once

#include "application/save_internal.hpp"
#include "sync/records.hpp"

namespace atri::sync
{
std::string StoreTree(const Repository& git, const save::Objects& objects, const Json& manifest);
Json ReadTree(const Repository& git, const std::string& tree, const save::Objects* destination = nullptr);
} // namespace atri::sync
