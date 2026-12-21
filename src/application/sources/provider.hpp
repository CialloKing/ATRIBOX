#pragma once

#include "application/metadata.hpp"
#include "platform/http.hpp"

#include <nlohmann/json.hpp>

namespace atri::sources
{
using Json = nlohmann::json;

std::string RequestText(const std::string& url, const std::string& body = "",
                        const std::vector<std::string>& headers = std::vector<std::string>());
Json Request(const std::string& url, const Json& body = nullptr,
             const std::vector<std::string>& headers = std::vector<std::string>());
const Json& Field(const Json& item, const char* key);
std::string Text(const Json& value);
std::string Text(const Json& item, const char* key);
void AppendLine(std::string& text, const std::string& line);
void AddCharacter(Fields& fields, const std::string& name, const std::string& voice);
std::string Lines(const Json& values, const char* key = "name");

// 适配器只填条目 ID 和字段。来源标识、ID 复核和统一报错由注册表负责。
Subjects LookupBangumi(const std::string& query, bool exact);
Subjects LookupVndb(const std::string& query, bool exact);
Subjects LookupSteam(const std::string& query, bool exact);
Subjects LookupCnGal(const std::string& query, bool exact);
Subjects LookupNextMoe(const std::string& query, bool exact);
Subjects LookupYmGal(const std::string& query, bool exact);
Subjects LookupErogameScape(const std::string& query, bool exact);
Subjects LookupHikarinagi(const std::string& query, bool exact);
Subjects LookupDlsite(const std::string& query, bool exact);
Subjects LookupTwoDFan(const std::string& query, bool exact);
bool HasTouchGalToken();
Subjects LookupTouchGal(const std::string& query, bool exact);
} // namespace atri::sources
