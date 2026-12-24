#pragma once

#include "core/result.hpp"
#include "platform/git.hpp"

namespace atri::sync
{
bool MissingGitHubCredentials(const GitReply& reply);
Error GitFailure(const GitReply& reply, std::string_view operation);
std::string GitHint(std::string_view code);
} // namespace atri::sync
