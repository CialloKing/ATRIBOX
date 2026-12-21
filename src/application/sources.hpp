#pragma once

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
int SourcePriority(const std::string& field, const std::string& source);
} // namespace atri
