#pragma once

#include "core/result.hpp"

#include <cstdint>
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
    std::int64_t revision;
    Fields external_ids;
    std::map<std::string, MetadataValue> fields;
    std::map<std::string, Fields> alternatives;
};

using Subjects = std::vector<Subject>;
const std::vector<std::string>& MetadataFields();
bool ValidExternalId(const std::string& source, const std::string& id);
Result<Subjects> SearchSubjects(const std::string& source, const std::string& query);
Result<Subject> FetchSubject(const std::string& source, const std::string& externalId);
Result<std::string> FetchCover(const std::string& url);
} // namespace atri
