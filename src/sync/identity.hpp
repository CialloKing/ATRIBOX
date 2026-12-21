#pragma once

#include "sync/records.hpp"

namespace atri::sync
{
void CheckProtocol(const Json& document);
std::string IdentityPath(const Json& document);
void AddIdentity(Main& main, const Json& document);
void ValidateIdentities(const Main& main);
void ResolveMerges(Main& main);
void DescribeIdentities(const Main& main, Json& result);
} // namespace atri::sync
