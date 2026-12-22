#pragma once

#include "application/save_internal.hpp"
#include "sync/cipher.hpp"
#include "sync/records.hpp"

namespace atri::sync
{
struct GitSaves
{
    const Repository& git;
    const Cipher& cipher;
    std::string repository;
    Index content;

    std::string Read(const std::string& context, const std::string& oid) const;
    std::string Write(const std::string& context, const std::string& bytes) const;
    std::string Store(const std::string& digest, const std::string& bytes);
};

void ValidateSnapshot(const Json& item);
std::string StoreTree(GitSaves& saves, const save::Objects& objects, const Json& manifest);
using Sizes = std::map<std::string, std::uint64_t>;
Json ReadTree(GitSaves& saves, const std::string& id, const std::string& tree,
              const save::Objects* destination = nullptr, Sizes* sizes = nullptr, bool verify = false);
} // namespace atri::sync
