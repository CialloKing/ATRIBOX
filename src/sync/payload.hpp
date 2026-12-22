#pragma once

#include "application/save_internal.hpp"
#include "sync/records.hpp"

namespace atri::sync
{
void ValidateSnapshot(const Json& item);
std::string StoreTree(const Repository& git, const save::Objects& objects, const Json& manifest);
using Sizes = std::map<std::string, std::uint64_t>;
Json ReadTree(const Repository& git, const std::string& tree, const save::Objects* destination = nullptr,
              Sizes* sizes = nullptr, bool verify = false);
} // namespace atri::sync
