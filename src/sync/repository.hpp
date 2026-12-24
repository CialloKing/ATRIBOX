#pragma once

#include "core/export.hpp"

#include "platform/git.hpp"

#include <filesystem>
#include <map>

namespace atri::sync
{
using Index = std::map<std::string, std::string>;
inline constexpr auto mainRef = "refs/heads/main";
inline constexpr auto savesRef = "refs/heads/saves";
inline constexpr auto tagPrefix = "refs/tags/saves/";

ATRIBOX_API bool Identifier(const std::string& value);
void Require(bool condition);
std::string Lookup(const Index& index, const std::string& key);
std::string GitLocation(const std::string& location);

class Repository
{
  public:
    Repository(const std::filesystem::path& directory, const std::string& location);
    Index Fetch(const std::string& tag = "", bool mainOnly = false);
    std::string CommitFiles(const Index& edits, const std::string& parent) const;
    std::string Blob(std::string_view bytes) const;
    std::string Read(const std::string& oid) const;
    Index ReadBlobs(const Index& files) const;
    std::string UpdateTree(const std::string& root, const Index& changes) const;
    Index Files(const std::string& tree) const;
    Index Children(const std::string& tree) const;
    std::string Tree(const Index& files, const Index& children = Index()) const;
    std::string Root(const std::string& commit, bool parentless = true) const;
    std::string Commit(const std::string& tree, const std::string& parent = "") const;
    std::uint64_t Reachable(const Index& refs) const;
    std::string Publish(const Index& old, const Index& changes) const;

  private:
    std::filesystem::path directory_;
    std::string location_;
    std::string httpsProxy_;
    std::string gitHubHelper_;
    mutable GitAuth auth_ = GitAuth::System;
    GitReply Remote(const std::vector<std::string>& args, std::string* objectFormat = nullptr) const;
    void OpenCache(const std::string& format);
    GitReply Call(const std::vector<std::string>& args, std::string_view input = "") const;
    std::string Checked(const std::vector<std::string>& args, std::string_view input = "") const;
    Index Refs() const;
    Index List(const std::string& tree, bool recursive) const;
};
} // namespace atri::sync
