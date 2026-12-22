#pragma once

#include "core/export.hpp"

#include "application/metadata.hpp"

#include <string>
#include <string_view>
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
ATRIBOX_API Result<Subject> FetchSubjectField(const std::string& source, const std::string& id,
                                              const std::string& field,
                                              MetadataLanguage language = MetadataLanguage::Default);
ATRIBOX_API bool ValidPortraitUrl(std::string_view url);
ATRIBOX_API Result<std::string> FetchPortrait(const std::string& url);

// 数值保留来源原样。没有明确量表的来源不根据某次评分猜测满分。
inline int RatingMaximum(const std::string& source)
{
    if (source == "vndb" || source == "erogamescape" || source == "steam")
    {
        return 100;
    }
    if (source == "bangumi" || source == "nextmoe")
    {
        return 10;
    }
    return source == "dlsite" ? 5 : 0;
}

// 自动识别和批量补全的输入已知是标题，不能把纯数字作品名当成用户输入的条目 ID。
inline std::string TitleQuery(const std::string& source, const std::string& title)
{
    if (source == "bangumi" && !title.empty() &&
        (title.find_first_not_of("0123456789") == title.npos || title.starts_with("title:")))
    {
        return "title:" + title;
    }
    return title;
}

// 只在用户输入边界接受条目链接。数据库、同步协议和来源回包仍要求规范 ID。
ATRIBOX_API std::string ParseExternalId(const std::string& source, const std::string& input);
ATRIBOX_API int SourcePriority(const SourceOrder& order, const std::string& field, const std::string& source);
} // namespace atri
