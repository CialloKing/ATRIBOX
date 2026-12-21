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
    Subjects (*lookup)(const std::string&, bool);
    int general;
    int publishing;
    int background;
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

bool VndbId(std::string_view id)
{
    return id.starts_with("v") && PositiveId<std::uint32_t>(id.substr(1));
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

// 顺序决定桌面列表，三个权重分别用于常规字段、英文名与发行资料、背景。权重越大越优先。
// clang-format off
const Provider providers[] =
{
    {
        MetadataSource("bangumi", "Bangumi", "297264"), PositiveId<std::uint32_t>, sources::LookupBangumi,
        60, 40, 50,
        {
            "https://lain.bgm.tv/pic/cover/"
        }
    },
    {
        MetadataSource("vndb", "VNDB", "v27448"), VndbId, sources::LookupVndb,
        50, 60, 40,
        {
            "https://t.vndb.org/cv/"
        }
    },
    {
        MetadataSource("steam", "Steam", "1230140"), PositiveId<std::uint32_t>, sources::LookupSteam,
        40, 50, 60,
        {
            "https://shared.akamai.steamstatic.com/store_item_assets/steam/apps/",
            "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/"
        }
    },
    {
        MetadataSource("cngal", "CnGal", "91"), PositiveId<std::int64_t>, sources::LookupCnGal,
        30, 30, 30,
        {
            "https://image.cngal.org/images/",
            "https://image.cngal.org/upload/",
            "https://image.cngal.org/ume_upload/",
            "https://media.st.dl.eccdnx.com/steam/apps/"
        }
    },
    {
        MetadataSource("nextmoe", "鲲 Galgame / NextMoe", "12"), PositiveId<std::int64_t>, sources::LookupNextMoe,
        10, 10, 10,
        {
            "https://image.kungal.iloveren.link/"
        }
    },
    {
        MetadataSource("ymgal", "月幕 Galgame", "35584"), PositiveId<std::int64_t>, sources::LookupYmGal,
        20, 20, 20,
        {
            "https://cdn.ymgal.games/archive/main/",
            "https://store.ymgal.games/archive/main/"
        }
    },
    {
        MetadataSource("erogamescape", "批评空间（经 NextMoe）", "29089"), PositiveId<std::int64_t>, sources::LookupErogameScape,
        1, 1, 1,
        {
        }
    },
    {
        MetadataSource("hikarinagi", "Hikarinagi", "38"), PositiveId<std::int64_t>, sources::LookupHikarinagi,
        9, 9, 9,
        {
            "https://imagesp.yurari.moe/galgame/",
            "https://imagesp.yurari.moe/images/"
        }
    },
    {
        MetadataSource("dlsite", "DLsite", "VJ014002"), DlsiteId, sources::LookupDlsite,
        7, 7, 7,
        {
            "https://img.dlsite.jp/modpub/images2/work/"
        }
    },
    {
        MetadataSource("2dfan", "2DFan", "8641"), PositiveId<std::int64_t>, sources::LookupTwoDFan,
        8, 8, 8,
        {
            "https://img.achost.top/uploads/subjects/packages/"
        },
        {
            "Referer: https://acgfan.top/"
        }
    },
    {
        MetadataSource("touchgal", "TouchGal（需令牌）", "abcd1234"), TouchGalId, sources::LookupTouchGal,
        6, 6, 6,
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

Result<Subjects> Lookup(const Provider& provider, const std::string& query, bool exact)
{
    try
    {
        auto matches = provider.lookup(query, exact);
        for (auto& item : matches)
        {
            item.source = provider.info.key;
            std::erase_if(item.fields,
                          [&](const auto& entry)
                          {
                              return (entry.first == "cover" && !AllowsCover(provider, entry.second)) ||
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

int SourcePriority(const std::string& field, const std::string& source)
{
    const auto* provider = FindProvider(source);
    if (!provider)
    {
        // 手工锁定在合并时单独判断，解除锁定后才按站点优先级取值。
        return 0;
    }
    if (field == "english" || field == "developer" || field == "edition")
    {
        return provider->publishing;
    }
    return field == "background" ? provider->background : provider->general;
}

bool ValidExternalId(const std::string& source, const std::string& id)
{
    const auto* provider = FindProvider(source);
    return provider && provider->valid(id);
}

Result<Subjects> SearchSubjects(const std::string& source, const std::string& query)
{
    if (query.find_first_not_of(" \t\r\n") == std::string::npos || query.size() > 512 ||
        query.find('\0') != std::string::npos)
    {
        return Error(2, "INVALID_QUERY", "请输入有效的检索词");
    }
    const auto* provider = FindProvider(source);
    if (!provider)
    {
        return Error(2, "INVALID_SOURCE", "请选择已注册的资料来源");
    }
    return Lookup(*provider, query, false);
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

Result<Subject> FetchSubject(const std::string& source, const std::string& externalId)
{
    const auto* provider = FindProvider(source);
    if (!provider || !provider->valid(externalId))
    {
        return Error(2, "INVALID_EXTERNAL_ID", "资料来源或外部 ID 无效");
    }
    auto result = Lookup(*provider, externalId, true);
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
} // namespace atri
