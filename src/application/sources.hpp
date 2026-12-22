#pragma once

#include "core/export.hpp"

#include "application/metadata.hpp"

#include <string>
#include <vector>

namespace atri
{
struct MetadataSource
{
    const char* key;
    const char* name;
    const char* example;
};

ATRIBOX_API std::vector<MetadataSource> MetadataSources();
// 只在用户输入边界接受条目链接。数据库、同步协议和来源回包仍要求规范 ID。
ATRIBOX_API std::string ParseExternalId(const std::string& source, const std::string& input);
ATRIBOX_API int SourcePriority(const SourceOrder& order, const std::string& field, const std::string& source);
} // namespace atri
