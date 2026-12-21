#pragma once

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
const SourceOrder& DefaultSourceOrder();
SourceOrder ReadSourceOrder(const std::filesystem::path& file);
Result<SourceOrder> SaveSourceOrder(const std::filesystem::path& file, const SourceOrder& order);
Metadata MergeMetadata(Metadata data, const SourceOrder& order, const Subjects& subjects = Subjects());
const std::vector<std::string>& MetadataFields();
bool ValidExternalId(const std::string& source, const std::string& id);
Result<Subjects> SearchSubjects(const std::string& source, const std::string& query);
Result<Subject> FetchSubject(const std::string& source, const std::string& externalId);
Result<std::string> FetchCover(const std::string& url);
} // namespace atri
