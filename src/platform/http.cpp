#include "platform/http.hpp"

#include <curl/curl.h>

#include <memory>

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

Result<std::string> PublicRequest(const std::string& url, const std::string& body)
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
#endif
    curl_easy_setopt(handle, CURLOPT_USERAGENT,
                     "CialloKing/AtriBox/" ATRIBOX_VERSION " (https://github.com/CialloKing/AtriBox)");
    curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(handle, CURLOPT_TIMEOUT, 18L);
    curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(handle, CURLOPT_WRITEFUNCTION, Write);
    curl_easy_setopt(handle, CURLOPT_WRITEDATA, &response);
    if (!body.empty())
    {
        headers.reset(curl_slist_append(nullptr, "Content-Type: application/json"));
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers.get());
        curl_easy_setopt(handle, CURLOPT_POSTFIELDS, body.c_str());
        curl_easy_setopt(handle, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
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
