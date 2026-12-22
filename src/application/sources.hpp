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
ATRIBOX_API int SourcePriority(const SourceOrder& order, const std::string& field, const std::string& source);
} // namespace atri
