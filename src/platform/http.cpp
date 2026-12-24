#include "platform/http.hpp"

#ifdef _WIN32
#include "core/path.hpp"
#include "platform/windows.hpp"
#include <winhttp.h>
#endif
#include <curl/curl.h>

#include <memory>
#include <optional>

namespace atri
{
namespace
{
class CurlRuntime
{
  public:
    CurlRuntime() : ready(curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK)
    {
    }
    ~CurlRuntime()
    {
        if (ready)
        {
            curl_global_cleanup();
        }
    }
    const bool ready;
};

#ifdef _WIN32
std::optional<std::string> SystemHttpsProxy(const std::string& url)
{
    // 空字符串保留 libcurl 的环境变量和 NO_PROXY 处理。解析失败则停止，避免意外直连。
    if (!url.starts_with("https://") || GetEnvironmentVariableW(L"HTTPS_PROXY", nullptr, 0) > 1 ||
        GetEnvironmentVariableW(L"ALL_PROXY", nullptr, 0) > 1)
    {
        return "";
    }

    using Session = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    Session session(WinHttpOpen(L"ATRIBOX", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0),
                    WinHttpCloseHandle);
    if (!session)
    {
        return std::nullopt;
    }

    // 同一目标按站点选择代理。不给自动配置脚本传搜索词、仓库路径、桶名或对象名。
    const auto origin = FromUtf8(url.substr(0, url.find_first_of("/?#", 8)) + "/");
    auto options = WINHTTP_AUTOPROXY_OPTIONS();
    options.dwFlags =
        WINHTTP_AUTOPROXY_ALLOW_AUTOCONFIG | WINHTTP_AUTOPROXY_ALLOW_STATIC | WINHTTP_AUTOPROXY_ALLOW_CM;
    auto info = WINHTTP_PROXY_INFO();
    if (!WinHttpGetProxyForUrl(session.get(), origin.c_str(), &options, &info))
    {
        const auto error = GetLastError();
        if (error == ERROR_NOT_FOUND || error == ERROR_WINHTTP_AUTODETECTION_FAILED)
        {
            return "";
        }
        return std::nullopt;
    }
    using Buffer = std::unique_ptr<void, decltype(&GlobalFree)>;
    Buffer proxy(info.lpszProxy, GlobalFree);
    Buffer bypass(info.lpszProxyBypass, GlobalFree);
    if (info.dwAccessType == WINHTTP_ACCESS_TYPE_NO_PROXY)
    {
        return "";
    }
    if (!info.lpszProxy || !*info.lpszProxy)
    {
        return std::nullopt;
    }

    // PAC 可返回一组候选，资料和同步请求使用同一个首选代理。
    const auto servers = Utf8(info.lpszProxy);
    return servers.substr(0, servers.find_first_of("; \t"));
}
#endif

struct Response
{
    std::string body;
    bool overflow = false;
};

std::size_t Write(char* input, std::size_t size, std::size_t count, void* context) noexcept
{
    auto& response = *static_cast<Response*>(context);
    constexpr std::size_t limit = 8 * 1024 * 1024;
    if (size != 1 || count > limit - response.body.size())
    {
        response.overflow = true;
        return 0;
    }
    try
    {
        response.body.append(input, count);
        return count;
    }
    catch (...)
    {
        // 不能让 C++ 异常越过 libcurl 的 C 回调。
        return 0;
    }
}
} // namespace

std::string ProxyHint(std::string_view code)
{
    if (code == "SYSTEM_PROXY_FAILED")
    {
        return "无法读取 Windows 系统代理，请检查代理地址和自动配置脚本。";
    }
    if (code == "REMOTE_PROXY_UNRESOLVED")
    {
        return "无法解析同步代理的主机名，请检查代理地址和 DNS 设置。";
    }
    if (code == "REMOTE_PROXY_AUTH_REQUIRED")
    {
        return "代理要求身份验证（HTTP 407），请核对代理登录信息。无需修改同步目标的密码。";
    }
    if (code == "REMOTE_PROXY_TUNNEL_FAILED")
    {
        return "代理未能建立到同步目标的隧道，请检查代理端口和目标站点的放行规则。";
    }
    return {};
}

std::string SyncHttpsProxy(const std::string& url)
{
#ifdef _WIN32
    auto proxy = SystemHttpsProxy(url);
    if (!proxy)
    {
        throw Error(8, "SYSTEM_PROXY_FAILED", ProxyHint("SYSTEM_PROXY_FAILED"), true);
    }
    return std::move(*proxy);
#else
    (void)url;
    return {};
#endif
}

bool CurlReady()
{
    static const CurlRuntime runtime;
    return runtime.ready;
}

std::string EncodeQuery(const std::string& value)
{
    std::string encoded;
    constexpr auto hex = "0123456789ABCDEF";
    for (const unsigned char c : value)
    {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
            c == '.' || c == '_' || c == '~')
        {
            encoded += static_cast<char>(c);
        }
        else
        {
            encoded += '%';
            encoded += hex[c >> 4];
            encoded += hex[c & 15];
        }
    }
    return encoded;
}

Result<std::string> PublicRequest(const std::string& url, const std::string& body,
                                  const std::vector<std::string>& extraHeaders, RequestMethod method)
{
    if (!CurlReady() || !url.starts_with("https://"))
    {
        return Error(8, "NETWORK_UNAVAILABLE", "无法初始化 HTTPS");
    }
    Response response;
    std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(nullptr, curl_slist_free_all);
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> request(curl_easy_init(), curl_easy_cleanup);
    if (!request)
    {
        return Error(8, "NETWORK_UNAVAILABLE", "无法创建网络请求");
    }
    auto* handle = request.get();
    curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
#ifdef _WIN32
    curl_easy_setopt(handle, CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));
    const auto proxy = SystemHttpsProxy(url);
    if (!proxy || (!proxy->empty() && curl_easy_setopt(handle, CURLOPT_PROXY, proxy->c_str()) != CURLE_OK))
    {
        return Error(8, "NETWORK_UNAVAILABLE", ProxyHint("SYSTEM_PROXY_FAILED"), true);
    }
#endif
    curl_easy_setopt(handle, CURLOPT_USERAGENT,
                     "CialloKing/ATRIBOX/" ATRIBOX_VERSION " (https://github.com/CialloKing/ATRIBOX)");
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 18L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, Write);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response);
    // PATCH 失败不能退回 POST。部分站点会将 POST 当作新建收藏。
    if (method == RequestMethod::Patch &&
        (body.empty() || curl_easy_setopt(handle, CURLOPT_CUSTOMREQUEST, "PATCH") != CURLE_OK))
    {
        return Error(8, "NETWORK_UNAVAILABLE", "无法创建更新请求");
    }
    if (!body.empty())
    {
        headers.reset(curl_slist_append(nullptr, method == RequestMethod::Form
                                                     ? "Content-Type: application/x-www-form-urlencoded"
                                                     : "Content-Type: application/json"));
        if (!headers)
        {
            return Error(8, "NETWORK_UNAVAILABLE", "无法创建网络请求头");
        }
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
    }
    for (const auto& header : extraHeaders)
    {
        // 不将站点返回的令牌解释成第二个请求头。
        if (header.find_first_of("\r\n") != std::string::npos || header.find('\0') != std::string::npos)
        {
            return Error(11, "INVALID_RESPONSE", "无效的资料站请求头");
        }
        auto* list = curl_slist_append(headers.get(), header.c_str());
        if (!list)
        {
            return Error(8, "NETWORK_UNAVAILABLE", "无法创建网络请求头");
        }
        headers.release();
        headers.reset(list);
    }
    if (curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get()) != CURLE_OK)
    {
        return Error(8, "NETWORK_UNAVAILABLE", "无法设置网络请求头");
    }
    const auto result = curl_easy_perform(handle);
    long status = 0;
    curl_easy_getinfo(handle, CURLINFO_RESPONSE_CODE, &status);
    if (response.overflow)
    {
        return Error(11, "RESPONSE_TOO_LARGE", "资料超过单次下载限制");
    }
    if (result == CURLE_OPERATION_TIMEDOUT)
    {
        return Error(15, "SOURCE_TIMEOUT", "数据源响应超时，本地资料保持不变", true);
    }
    if (result != CURLE_OK)
    {
        return Error(8, "SOURCE_UNAVAILABLE", "无法连接数据源，本地资料保持不变", true);
    }
    if (method == RequestMethod::Form && (status == 400 || status == 401 || status == 403))
    {
        return Error(5, "OAUTH_REJECTED", "站点拒绝授权，请检查应用配置并重新登录");
    }
    if (status == 401 && !extraHeaders.empty())
    {
        return Error(8, "SOURCE_UNAUTHORIZED", "资料站拒绝了访问令牌");
    }
    if (status == 403 && method == RequestMethod::Patch)
    {
        return Error(5, "SOURCE_WRITE_DENIED", "站点拒绝写回，请检查访问令牌的收藏写入权限");
    }
    if (status == 404)
    {
        return Error(3, "SUBJECT_NOT_FOUND", "数据源中没有此条目");
    }
    if (status < 200 || status >= 300)
    {
        return Error(8, "SOURCE_HTTP_ERROR", "数据源返回 HTTP " + std::to_string(status),
                     status == 429 || status >= 500);
    }
    return std::move(response.body);
}
} // namespace atri
