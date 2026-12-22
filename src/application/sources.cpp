#include "application/sources.hpp"
#include "application/sources/provider.hpp"

#include <algorithm>
#include <charconv>
#include <string_view>

namespace atri
{
namespace
{
struct Provider
{
    MetadataSource info;
    bool (*valid)(std::string_view);
    Subjects (*lookup)(const std::string&, bool, MetadataLanguage);
    std::vector<std::string_view> covers;
    std::vector<std::string> coverHeaders = std::vector<std::string>();
};

template <class Integer> bool PositiveId(std::string_view id)
{
    if (id.empty() || id.front() == '0')
    {
        return false;
    }
    Integer value;
    const auto end = id.data() + id.size();
    const auto result = std::from_chars(id.data(), end, value);
    return result.ec == std::errc() && result.ptr == end && value > 0;
}

template <char Prefix> bool VndbId(std::string_view id)
{
    return id.starts_with(Prefix) && PositiveId<std::uint32_t>(id.substr(1));
}

bool DlsiteId(std::string_view id)
{
    // 旧作品使用六位编号，新作品使用八位。保留商品编号中的前导零。
    return (id.size() == 8 || id.size() == 10) && (id.starts_with("RJ") || id.starts_with("VJ")) &&
           id.find_first_not_of("0123456789", 2) == id.npos && id.find_first_not_of('0', 2) != id.npos;
}

bool TouchGalId(std::string_view id)
{
    return id.size() == 8 &&
           id.find_first_not_of("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") == id.npos;
}

// 顺序决定桌面列表，也是未指定来源顺序时的回退顺序。
// clang-format off
const Provider providers[] =
{
    {
        MetadataSource("bangumi", "Bangumi", "297264"), PositiveId<std::uint32_t>, sources::LookupBangumi,
        {
            "https://lain.bgm.tv/pic/cover/"
        }
    },
    {
        MetadataSource("vndb", "VNDB", "v27448"), VndbId<'v'>, sources::LookupVndb,
        {
            "https://t.vndb.org/cv/"
        }
    },
    {
        MetadataSource("steam", "Steam", "1230140"), PositiveId<std::uint32_t>, sources::LookupSteam,
        {
            "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/",
            "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/"
        }
    },
    {
        MetadataSource("cngal", "CnGal", "91"), PositiveId<std::int64_t>, sources::LookupCnGal,
        {
            "https://image.cngal.org/images/",
            "https://image.cngal.org/upload/",
            "https://image.cngal.org/ume_upload/",
            "https://media.st.dl.eccdnx.com/steam/apps/"
        }
    },
    {
        MetadataSource("nextmoe", "鲲 Galgame / NextMoe", "12"), PositiveId<std::int64_t>, sources::LookupNextMoe,
        {
            "https://image.kungal.iloveren.link/"
        }
    },
    {
        MetadataSource("ymgal", "月幕 Galgame", "35584"), PositiveId<std::int64_t>, sources::LookupYmGal,
        {
            "https://cdn.ymgal.games/archive/main/",
            "https://store.ymgal.games/archive/main/"
        }
    },
    {
        MetadataSource("erogamescape", "批评空间（经 NextMoe）", "29089"), PositiveId<std::int64_t>, sources::LookupErogameScape,
        {
        }
    },
    {
        MetadataSource("hikarinagi", "Hikarinagi", "38"), PositiveId<std::int64_t>, sources::LookupHikarinagi,
        {
            "https://imagesp.yurari.moe/galgame/",
            "https://imagesp.yurari.moe/images/"
        }
    },
    {
        MetadataSource("dlsite", "DLsite", "VJ014002"), DlsiteId, sources::LookupDlsite,
        {
            "https://img.dlsite.jp/modpub/images2/work/"
        }
    },
    {
        MetadataSource("2dfan", "2DFan", "8641"), PositiveId<std::int64_t>, sources::LookupTwoDFan,
        {
            "https://img.achost.top/uploads/subjects/packages/"
        },
        {
            "Referer: https://acgfan.top/"
        }
    },
    {
        MetadataSource("touchgal", "TouchGal（需令牌）", "abcd1234"), TouchGalId, sources::LookupTouchGal,
        {
        }
    },
    {
        MetadataSource("vndb-release", "VNDB Release", "r42"), VndbId<'r'>, sources::LookupVndbRelease,
        {
        }
    }
};
// clang-format on

bool AllowsCover(const Provider& provider, const std::string& url)
{
    return std::ranges::any_of(provider.covers,
                               [&](const auto prefix)
                               {
                                   return url.starts_with(prefix);
                               });
}

const Provider* FindProvider(const std::string& key)
{
    for (const auto& provider : providers)
    {
        if (key == provider.info.key)
        {
            return &provider;
        }
    }
    return nullptr;
}

Result<Subjects> Lookup(const Provider& provider, const std::string& query, bool exact,
                        MetadataLanguage language)
{
    try
    {
        auto matches = provider.lookup(query, exact, language);
        for (auto& item : matches)
        {
            item.source = provider.info.key;
            std::erase_if(item.fields,
                          [&](const auto& entry)
                          {
                              return entry.second.find('\0') != std::string::npos ||
                                     (entry.first == "cover" && !AllowsCover(provider, entry.second)) ||
                                     entry.second.find_first_not_of(" \t\r\n") == std::string::npos;
                          });
        }
        // 不用远端返回的其他 ID 代替用户指定的条目，也不展示无法再次预览的候选。
        std::erase_if(matches,
                      [&](const Subject& item)
                      {
                          return !provider.valid(item.external_id) || (exact && query != item.external_id) ||
                                 (!item.fields.contains("name_cn") && !item.fields.contains("english") &&
                                  !item.fields.contains("original"));
                      });
        return matches;
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const sources::Json::exception&)
    {
        return Error(11, "INVALID_RESPONSE", "无法解析资料，未修改本地记录");
    }
}
} // namespace

std::vector<MetadataSource> MetadataSources()
{
    std::vector<MetadataSource> result;
    for (const auto& provider : providers)
    {
        result.push_back(provider.info);
    }
    return result;
}

int SourcePriority(const SourceOrder& order, const std::string& field, const std::string& source)
{
    if (const auto it = order.find(field); it != order.end())
    {
        const auto& sites = it->second;
        const auto found = std::ranges::find(sites, source);
        if (found != sites.end())
        {
            return static_cast<int>(std::size(providers) + (sites.end() - found));
        }
    }
    const auto* provider = FindProvider(source);
    return provider ? static_cast<int>(std::end(providers) - provider) : 0;
}

bool ValidExternalId(const std::string& source, const std::string& id)
{
    const auto* provider = FindProvider(source);
    return provider && provider->valid(id);
}

std::string ParseExternalId(const std::string& source, const std::string& input)
{
    if (ValidExternalId(source, input))
    {
        return input;
    }
    if (source != "bangumi" || input.size() > 2048 || input.find_first_of("\r\n\\") != input.npos ||
        input.find('\0') != input.npos)
    {
        return "";
    }
    // 仅提取固定站点的作品编号。查询参数、片段或用户粘贴的网址不会成为网络请求地址。
    std::string_view url(input);
    url = url.substr(0, url.find_first_of("?#"));
    constexpr std::string_view prefix = "/subject/";
    const auto path = url.find(prefix);
    if (path == url.npos)
    {
        return "";
    }
    std::string host(url.substr(0, path));
    for (char& ch : host)
    {
        if (ch >= 'A' && ch <= 'Z')
        {
            ch = static_cast<char>(ch + 'a' - 'A');
        }
    }
    std::string_view domain(host);
    if (domain.starts_with("https://"))
    {
        domain.remove_prefix(8);
    }
    else if (domain.starts_with("http://"))
    {
        domain.remove_prefix(7);
    }
    if (domain != "bgm.tv" && domain != "bangumi.tv" && domain != "chii.in")
    {
        return "";
    }
    auto id = url.substr(path + prefix.size());
    if (id.ends_with('/'))
    {
        id.remove_suffix(1);
    }
    return PositiveId<std::uint32_t>(id) ? std::string(id) : "";
}

Result<Subjects> SearchSubjects(const std::string& source, const std::string& query,
                                MetadataLanguage language)
{
    const bool link = query.find("://") != query.npos || query.find("/subject/") != query.npos;
    if (link ||
        (source == "bangumi" && !query.empty() && query.find_first_not_of("0123456789") == query.npos))
    {
        if (source != "bangumi")
        {
            return Error(2, "INVALID_QUERY", "请使用标题检索，条目链接仅适用于 Bangumi");
        }
        auto detail = FetchSubject(source, query, language);
        if (auto* error = std::get_if<Error>(&detail))
        {
            return *error;
        }
        Subjects result;
        result.push_back(std::get<Subject>(std::move(detail)));
        return result;
    }
    const auto term = source == "bangumi" && query.starts_with("title:") ? query.substr(6) : query;
    if (term.find_first_not_of(" \t\r\n") == std::string::npos || term.size() > 512 ||
        term.find('\0') != std::string::npos)
    {
        return Error(2, "INVALID_QUERY", "请输入有效的检索词");
    }
    const auto* provider = FindProvider(source);
    if (!provider)
    {
        return Error(2, "INVALID_SOURCE", "请选择已注册的资料来源");
    }
    return Lookup(*provider, term, false, language);
}

bool ValidPortraitUrl(std::string_view url)
{
    // 图片地址也可能来自同步或手填，下载前重新验证完整的图床路径。
    constexpr std::string_view prefix = "https://t.vndb.org/ch/";
    if (!url.starts_with(prefix) || !url.ends_with(".jpg") || url.size() > 80)
    {
        return false;
    }
    url.remove_prefix(prefix.size());
    url.remove_suffix(4);
    return url.size() > 3 && url[2] == '/' && url.substr(0, 2).find_first_not_of("0123456789") == url.npos &&
           PositiveId<std::uint64_t>(url.substr(3));
}

Result<std::string> FetchPortrait(const std::string& url)
{
    if (!ValidPortraitUrl(url))
    {
        return Error(5, "UNSUPPORTED_IMAGE_SOURCE", "仅支持 VNDB 角色图片");
    }
    return PublicRequest(url);
}

Result<std::string> FetchCover(const std::string& url)
{
    // 即使是手工字段，也只能下载已登记的站点图片。
    for (const auto& provider : providers)
    {
        if (AllowsCover(provider, url))
        {
            return PublicRequest(url, "", provider.coverHeaders);
        }
    }
    return Error(5, "UNSUPPORTED_IMAGE_SOURCE", "仅支持从已知的资料站点下载封面");
}

Result<Subject> FetchSubject(const std::string& source, const std::string& externalId,
                             MetadataLanguage language)
{
    const auto* provider = FindProvider(source);
    const auto id = ParseExternalId(source, externalId);
    if (!provider || id.empty())
    {
        return Error(2, "INVALID_EXTERNAL_ID", "资料来源或外部 ID 无效");
    }
    auto result = Lookup(*provider, id, true, language);
    if (const auto* error = std::get_if<Error>(&result))
    {
        return *error;
    }
    auto& list = std::get<Subjects>(result);
    if (list.size() != 1)
    {
        return Error(3, "SUBJECT_NOT_FOUND", "数据源没有返回对应的游戏条目");
    }
    return std::move(list.front());
}

Result<Subject> FetchSubjectField(const std::string& source, const std::string& id, const std::string& field,
                                  MetadataLanguage language)
{
    const auto& names = MetadataFields();
    if (std::ranges::find(names, field) == names.end())
    {
        return Error(2, "INVALID_FIELD", "请选择要刷新的资料字段");
    }
    auto fetched = FetchSubject(source, id, language);
    if (auto* error = std::get_if<Error>(&fetched))
    {
        return *error;
    }
    // 在合并与审批之前缩小写入范围。未选字段即使在同一响应里有新值也不入库。
    auto& subject = std::get<Subject>(fetched);
    auto value = subject.fields.extract(field);
    if (value.empty())
    {
        return Error(3, "SOURCE_FIELD_MISSING", "该站点未提供所选字段，已保留原资料");
    }
    subject.fields.clear();
    subject.fields.insert(std::move(value));
    return std::move(subject);
}
} // namespace atri
