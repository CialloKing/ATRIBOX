#pragma once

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

std::vector<MetadataSource> MetadataSources();
int SourcePriority(const SourceOrder& order, const std::string& field, const std::string& source);
} // namespace atri
