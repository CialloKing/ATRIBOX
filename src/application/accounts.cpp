#include "application/accounts.hpp"
#include "platform/credential.hpp"

#include <algorithm>
#include <sodium.h>
#include <system_error>

#ifndef _WIN32
#include <map>
#include <mutex>
#endif

namespace atri::accounts
{
namespace
{
struct Provider
{
    const char* name;
    const char* target;
    const char* environment;
};

Provider Describe(Service service)
{
    if (service == Service::TouchGal)
    {
        return Provider("TouchGal", "AtriBox/metadata/touchgal", "ATRIBOX_TOUCHGAL_TOKEN");
    }
    if (service == Service::Vndb)
    {
        return Provider("VNDB", "AtriBox/metadata/vndb", "ATRIBOX_VNDB_TOKEN");
    }
    return Provider("Bangumi", "AtriBox/metadata/bangumi", "ATRIBOX_BANGUMI_TOKEN");
}

bool VndbToken(std::string_view token)
{
    // Kana 使用 32 个小写 z-base-32 字符，官网展示的分隔符可以省略。
    constexpr std::string_view alphabet = "ybndrfg8ejkmcpqxot1uwisza345h769";
    constexpr std::string_view pattern = "xxxx-xxxxx-xxxxx-xxxx-xxxxx-xxxxx-xxxx";
    if (token.size() == 32)
    {
        return token.find_first_not_of(alphabet) == token.npos;
    }
    return std::ranges::equal(token, pattern,
                              [alphabet](char c, char expected)
                              {
                                  return expected == '-' ? c == '-' : alphabet.find(c) != alphabet.npos;
                              });
}
} // namespace

bool ValidToken(Service service, const std::string& token)
{
    if (token.empty() || token.size() > 4096)
    {
        return false;
    }
    constexpr std::string_view prefix = "tgal_live_";
    if (service == Service::TouchGal)
    {
        return token.starts_with(prefix) && token.size() > prefix.size() &&
               std::ranges::all_of(token,
                                   [](unsigned char c)
                                   {
                                       return c > 32 && c < 127;
                                   });
    }
    if (service == Service::Vndb)
    {
        return VndbToken(token);
    }
    // 有明确特征的其他站点令牌也符合 Bearer 字符集，避免误发。
    return !token.starts_with(prefix) && !(token.find('-') != token.npos && VndbToken(token)) &&
           token.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~+/=") ==
               token.npos;
}

namespace
{
#ifndef _WIN32
// 没有系统凭据写入支持时只保留在进程内，避免通过环境变量传给启动的游戏。
std::mutex mutex;
std::map<Service, std::string> temporary;
#endif

std::string Read(Service service, bool& local)
{
    const auto provider = Describe(service);
#ifndef _WIN32
    std::lock_guard lock(mutex);
    if (const auto it = temporary.find(service); it != temporary.end())
    {
        local = true;
        return it->second;
    }
#endif
    try
    {
        return ReadCredential(provider.target, provider.environment, false, &local);
    }
    catch (const std::system_error&)
    {
        throw Error(5, "INVALID_CREDENTIAL", "无法读取令牌，请检查凭据编码");
    }
}

Error Invalid(Service service)
{
    return Error(5, "INVALID_CREDENTIAL", "请检查 " + std::string(Describe(service).name) + " 令牌格式");
}
} // namespace

TokenStatus Status(Service service)
{
    bool local = false;
    auto status = TokenStatus(Source::Missing, false, Describe(service).environment);
    try
    {
        auto token = Read(service, local);
        if (!token.empty())
        {
            status.source = Source::Environment;
            status.valid = ValidToken(service, token);
            sodium_memzero(token.data(), token.size());
        }
    }
    catch (const Error&)
    {
        // 已存在但无法解码的系统凭据仍需允许替换或移除。
        status.source = Source::Environment;
    }
    if (local)
    {
        status.source = Source::Local;
    }
    return status;
}

Result<bool> Save(Service service, const std::string& token)
{
    if (!ValidToken(service, token))
    {
        return Invalid(service);
    }
#ifdef _WIN32
    const auto provider = Describe(service);
    return WriteCredential(provider.target, provider.name, token);
#else
    std::lock_guard lock(mutex);
    auto& value = temporary[service];
    sodium_memzero(value.data(), value.size());
    value = token;
    return true;
#endif
}

Result<bool> Remove(Service service)
{
#ifdef _WIN32
    return DeleteCredential(Describe(service).target);
#else
    std::lock_guard lock(mutex);
    if (auto it = temporary.find(service); it != temporary.end())
    {
        sodium_memzero(it->second.data(), it->second.size());
        temporary.erase(it);
    }
    return true;
#endif
}

std::string Authorization(Service service)
{
    bool local = false;
    auto token = Read(service, local);
    if (token.empty())
    {
        const auto provider = Describe(service);
        throw Error(5, "SOURCE_TOKEN_REQUIRED",
                    "请在设置的外部账号中配置 " + std::string(provider.name) + " 令牌，或设置 " +
                        provider.environment);
    }
    if (!ValidToken(service, token))
    {
        sodium_memzero(token.data(), token.size());
        throw Invalid(service);
    }
    auto header = (service == Service::Vndb ? "Authorization: Token " : "Authorization: Bearer ") + token;
    sodium_memzero(token.data(), token.size());
    return header;
}
} // namespace atri::accounts
