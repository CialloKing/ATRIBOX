#include "core/path.hpp"
#include "core/result.hpp"
#include "platform/registry.hpp"

#include <algorithm>
#include <memory>
#include <nlohmann/json.hpp>
#include <vector>

#define NOMINMAX
#include <windows.h>

namespace atri
{
namespace
{
using Json = nlohmann::json;
using Key = std::unique_ptr<std::remove_pointer_t<HKEY>, decltype(&RegCloseKey)>;
constexpr std::size_t limit = 64 * 1024 * 1024;

void Check(LSTATUS result)
{
    if (result != ERROR_SUCCESS)
    {
        throw Error(result == ERROR_ACCESS_DENIED ? 5 : 9, "REGISTRY_ERROR",
                    "无法读写选定注册表项，系统错误码 " + std::to_string(result));
    }
}

void Require(bool valid)
{
    if (!valid)
    {
        throw Error(11, "INVALID_REGISTRY", "注册表位置或内容不符合确认的子树范围");
    }
}

void CheckPart(const std::string& part)
{
    Require(!part.empty() && part != "." && part != ".." && part.size() <= 1020 &&
            part.find_first_of("/\\") == std::string::npos && part.find('\0') == std::string::npos);
}

Key Open(const std::string& path, bool write = false)
{
    Require(path.starts_with("Software/") && std::ranges::count(path, '/') <= 64 && !path.ends_with('/'));
    Key current(nullptr, RegCloseKey);
    std::size_t offset = 0;
    for (;;)
    {
        const auto end = path.find('/', offset);
        const auto name = path.substr(offset, end - offset);
        CheckPart(name);
        const auto wide = FromUtf8(name).native();
        const auto parent = current ? current.get() : HKEY_CURRENT_USER;
        HKEY key = nullptr;
        const REGSAM access = KEY_READ | ((write && end == std::string::npos) ? KEY_SET_VALUE : 0);
        auto rc = RegOpenKeyExW(parent, wide.c_str(), REG_OPTION_OPEN_LINK, access, &key);
        if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND)
        {
            if (!write)
            {
                return Key(nullptr, RegCloseKey);
            }
            rc = RegCreateKeyExW(parent, wide.c_str(), 0, nullptr, 0, access, nullptr, &key, nullptr);
        }
        Check(rc);
        current.reset(key);
        // 逐级打开链接自身，防止中间键重定向到确认范围外。
        DWORD type = 0;
        rc = RegQueryValueExW(key, L"SymbolicLinkValue", nullptr, &type, nullptr, nullptr);
        Require(rc == ERROR_FILE_NOT_FOUND || (rc == ERROR_SUCCESS && type != REG_LINK));
        if (end == std::string::npos)
        {
            return current;
        }
        offset = end + 1;
    }
}

void Collect(Json& tree, const std::string& base, const std::string& relative, std::size_t& total)
{
    const auto key = Open(relative.empty() ? base : base + "/" + relative);
    if (!key)
    {
        Require(relative.empty());
        return;
    }
    auto& values = tree[relative] = Json::object();
    std::wstring name(16384, L'\0');
    for (DWORD i = 0;; ++i)
    {
        DWORD length = static_cast<DWORD>(name.size()), size = 0, type = 0;
        const auto rc = RegEnumValueW(key.get(), i, name.data(), &length, nullptr, &type, nullptr, &size);
        if (rc == ERROR_NO_MORE_ITEMS)
        {
            break;
        }
        Check(rc);
        total += size + length * sizeof(wchar_t) + 16;
        Require(type != REG_LINK && total <= limit);
        std::vector<std::uint8_t> bytes(size);
        const auto label = name.substr(0, length);
        Check(RegQueryValueExW(key.get(), label.c_str(), nullptr, &type, bytes.data(), &size));
        Require(size == bytes.size() && type != REG_LINK);
        auto& value = values[Utf8(label)];
        value["type"] = type;
        value["bytes"] = Json::binary(std::move(bytes));
    }
    for (DWORD i = 0;; ++i)
    {
        DWORD length = static_cast<DWORD>(name.size());
        const auto rc = RegEnumKeyExW(key.get(), i, name.data(), &length, nullptr, nullptr, nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS)
        {
            break;
        }
        Check(rc);
        const auto sub = Utf8(name.substr(0, length));
        CheckPart(sub);
        Collect(tree, base, relative.empty() ? sub : relative + "/" + sub, total);
    }
}

Json Decode(const std::string& bytes)
{
    if (bytes.empty())
    {
        return Json::object();
    }
    Require(bytes.size() <= limit);
    const auto tree = Json::from_cbor(bytes, true, false);
    Require(tree.is_object() && tree.contains(""));
    for (const auto& [path, values] : tree.items())
    {
        Require(values.is_object() && std::ranges::count(path, '/') < 60);
        if (!path.empty())
        {
            const auto slash = path.rfind('/');
            CheckPart(path.substr(slash == std::string::npos ? 0 : slash + 1));
            Require(path.front() != '/' &&
                    tree.contains(slash == std::string::npos ? "" : path.substr(0, slash)));
        }
        for (const auto& [name, item] : values.items())
        {
            Require(name.find('\0') == std::string::npos && item.is_object() && item.contains("bytes") &&
                    item.at("bytes").is_binary() && item.contains("type") &&
                    item.at("type").is_number_unsigned() && item.at("type") <= REG_QWORD &&
                    item.at("type") != REG_LINK);
        }
    }
    return tree;
}

std::string Base(const std::filesystem::path& relative)
{
    auto path = Utf8(relative);
    std::ranges::replace(path, '\\', '/');
    Require(path.starts_with("Software/") && std::ranges::count(path, '/') >= 2);
    return path;
}
} // namespace

std::string ReadRegistry(const std::filesystem::path& relative)
{
    Json tree = Json::object();
    std::size_t total = 0;
    Collect(tree, Base(relative), "", total);
    if (tree.empty())
    {
        return "";
    }
    const auto bytes = Json::to_cbor(tree);
    Require(bytes.size() <= limit);
    return std::string(bytes.begin(), bytes.end());
}

void CheckRegistry(const std::string& bytes)
{
    Decode(bytes);
}

bool RegistryTransition(const std::string& before, const std::string& current, const std::string& after)
{
    // RegSetValueEx 按值写入。中断时每个键和每个值都必须处于两个已知状态之一。
    const auto old = Decode(before);
    const auto now = Decode(current);
    const auto next = Decode(after);
    const auto valid = [&](const Json& tree)
    {
        for (const auto& [key, values] : tree.items())
        {
            if (now.contains(key) != old.contains(key) && now.contains(key) != next.contains(key))
            {
                return false;
            }
            for (const auto& [name, value] : values.items())
            {
                auto get = [&](const Json& source) -> const Json*
                {
                    if (source.contains(key) && source.at(key).contains(name))
                    {
                        return &source.at(key).at(name);
                    }
                    return nullptr;
                };
                auto matches = [&](const Json& source)
                {
                    const auto* a = get(source);
                    const auto* b = get(now);
                    return a && b ? *a == *b : a == b;
                };
                if (!matches(old) && !matches(next))
                {
                    return false;
                }
            }
        }
        return true;
    };
    return valid(old) && valid(now) && valid(next);
}

void RestoreRegistry(const std::filesystem::path& relative, const std::string& before,
                     const std::string& after)
{
    const auto old = Decode(before);
    const auto next = Decode(after);
    const auto root = Base(relative);
    if (ReadRegistry(relative) != before)
    {
        throw Error(7, "SAVE_CHANGED", "注册表内容已变化，请重新预览");
    }
    // 先处理最深的子键，只移除旧清单明确记录的值和已经为空的键。
    for (auto it = old.rbegin(); it != old.rend(); ++it)
    {
        const auto path = it.key().empty() ? root : root + "/" + it.key();
        auto key = Open(path, true);
        for (const auto& [name, value] : it.value().items())
        {
            if (!next.contains(it.key()) || !next.at(it.key()).contains(name))
            {
                Check(RegDeleteValueW(key.get(), FromUtf8(name).c_str()));
            }
        }
        if (!next.contains(it.key()))
        {
            DWORD children = 0, values = 0;
            Check(RegQueryInfoKeyW(key.get(), nullptr, nullptr, nullptr, &children, nullptr, nullptr, &values,
                                   nullptr, nullptr, nullptr, nullptr));
            Require(!children && !values);
            key.reset();
            const auto slash = path.rfind('/');
            const auto parent = Open(path.substr(0, slash));
            Require(parent != nullptr);
            Check(RegDeleteKeyW(parent.get(), FromUtf8(path.substr(slash + 1)).c_str()));
        }
    }
    for (const auto& [path, values] : next.items())
    {
        const auto key = Open(path.empty() ? root : root + "/" + path, true);
        for (const auto& [name, item] : values.items())
        {
            const auto& raw = item.at("bytes").get_binary();
            Check(RegSetValueExW(key.get(), FromUtf8(name).c_str(), 0, item.at("type").get<DWORD>(),
                                 raw.data(), static_cast<DWORD>(raw.size())));
        }
    }
    if (ReadRegistry(relative) != after)
    {
        throw Error(11, "RESTORE_VERIFY_FAILED", "注册表写入后复核失败");
    }
}
} // namespace atri
