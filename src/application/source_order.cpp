#include "application/sources.hpp"
#include "application/store.hpp"

#include <algorithm>
#include <fstream>
#include <nlohmann/json.hpp>

namespace atri
{
namespace fs = std::filesystem;
namespace
{
void Complete(std::vector<std::string>& sites)
{
    for (const auto& provider : MetadataSources())
    {
        if (std::ranges::find(sites, provider.key) == sites.end())
        {
            sites.emplace_back(provider.key);
        }
    }
}
} // namespace

const SourceOrder& DefaultSourceOrder()
{
    static const auto defaults = []
    {
        SourceOrder order;
        const auto prefer = [&](const char* field, auto... sites)
        {
            auto& list = order[field];
            (list.emplace_back(sites), ...);
            Complete(list);
        };
        prefer("name_cn", "bangumi", "nextmoe", "vndb");
        prefer("original", "vndb", "bangumi", "steam");
        prefer("english", "vndb", "steam", "bangumi", "vndb-release");
        prefer("cover", "nextmoe", "bangumi", "vndb");
        prefer("description", "bangumi", "nextmoe", "hikarinagi");
        prefer("developer", "vndb", "steam", "bangumi");
        prefer("released", "vndb", "bangumi", "steam");
        prefer("edition", "vndb-release", "steam", "vndb", "bangumi");
        prefer("background", "steam", "vndb");
        return order;
    }();
    return defaults;
}

SourceOrder ReadSourceOrder(const fs::path& file)
{
    auto result = DefaultSourceOrder();
    const auto path = file.parent_path() / "metadata-order.json";
    std::error_code ec;
    // 偏好文件损坏或来源注册表发生变化时，作品、快照和同步仍须可读。
    if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) > 65536)
    {
        return result;
    }
    std::ifstream input(path, std::ios::binary);
    const auto data = nlohmann::json::parse(input, nullptr, false);
    for (auto& [field, sites] : result)
    {
        if (!data.contains(field) || !data.at(field).is_array())
        {
            continue;
        }
        std::vector<std::string> preferred;
        for (const auto& key : data.at(field))
        {
            if (key.is_string() &&
                std::ranges::find(sites, key.get_ref<const std::string&>()) != sites.end() &&
                std::ranges::find(preferred, key.get_ref<const std::string&>()) == preferred.end())
            {
                preferred.push_back(key.get<std::string>());
            }
        }
        if (!preferred.empty())
        {
            Complete(preferred);
            sites = std::move(preferred);
        }
    }
    return result;
}

Result<SourceOrder> SaveSourceOrder(const fs::path& file, const SourceOrder& order)
{
    const auto& defaults = DefaultSourceOrder();
    auto data = nlohmann::json::object();
    for (const auto& [field, sites] : order)
    {
        if (!defaults.contains(field) || !std::ranges::is_permutation(sites, defaults.at(field)))
        {
            return Error(2, "INVALID_SOURCE_ORDER", "请为每个字段排列已注册的来源，每站只出现一次");
        }
        if (sites != defaults.at(field))
        {
            data[field] = sites;
        }
    }
    if (defaults.size() != order.size())
    {
        return Error(2, "INVALID_SOURCE_ORDER", "请填写完整的字段来源顺序");
    }
    const auto path = file.parent_path() / "metadata-order.json";
    const auto temp = file.parent_path() / ("metadata-order-" + NewId() + ".tmp");
    try
    {
        storage::CheckLocalDatabase(file);
        if (!file.parent_path().empty())
        {
            fs::create_directories(file.parent_path());
        }
        // 整份替换，其他进程只能读到应用前或应用后的完整配置。
        std::ofstream out(temp, std::ios::binary);
        out.exceptions(std::ios::failbit | std::ios::badbit);
        out << data.dump(2) << '\n';
        out.close();
        fs::rename(temp, path);
        return order;
    }
    catch (const std::system_error&)
    {
        std::error_code ec;
        fs::remove(temp, ec);
        return Error(9, "SOURCE_ORDER_WRITE_FAILED", "无法保存资料来源顺序，请检查档案目录");
    }
    catch (const Error& error)
    {
        return error;
    }
}
} // namespace atri
