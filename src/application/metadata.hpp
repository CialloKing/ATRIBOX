#pragma once

#include "core/export.hpp"

#include "core/result.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace atri
{
using Fields = std::map<std::string, std::string>;

enum class MetadataLanguage
{
    Default,
    Chinese,
    English,
    Japanese
};

struct Subject
{
    std::string source;
    std::string external_id;
    Fields fields = Fields();
    // 跨站 ID 仅用于核对，不随字段自动写入外部关联。
    Fields references = Fields();
};

struct MetadataValue
{
    std::string value;
    std::string source;
    bool locked = false;
};

struct Metadata
{
    std::string game_id;
    std::int64_t revision = 0;
    Fields external_ids;
    std::map<std::string, MetadataValue> fields;
    std::map<std::string, Fields> alternatives;
};

using Subjects = std::vector<Subject>;
using SourceOrder = std::map<std::string, std::vector<std::string>>;
ATRIBOX_API const SourceOrder& DefaultSourceOrder();
ATRIBOX_API SourceOrder ReadSourceOrder(const std::filesystem::path& file);
ATRIBOX_API Result<SourceOrder> SaveSourceOrder(const std::filesystem::path& file, const SourceOrder& order);
ATRIBOX_API Metadata MergeMetadata(Metadata data, const SourceOrder& order,
                                   const Subjects& subjects = Subjects());
ATRIBOX_API const std::vector<std::string>& MetadataFields();
ATRIBOX_API bool ValidExternalId(const std::string& source, const std::string& id);
ATRIBOX_API Result<Subjects> SearchSubjects(const std::string& source, const std::string& query,
                                            MetadataLanguage language = MetadataLanguage::Default);
ATRIBOX_API Result<Subject> FetchSubject(const std::string& source, const std::string& externalId,
                                         MetadataLanguage language = MetadataLanguage::Default);
ATRIBOX_API Result<std::string> FetchCover(const std::string& url);
} // namespace atri
