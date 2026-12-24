#include "platform/remote.hpp"
#include "core/path.hpp"
#include "platform/credential.hpp"
#include "platform/http.hpp"
#include "sync/repository.hpp"

#ifdef _WIN32
#include "platform/windows.hpp"
#endif
#include <curl/curl.h>
#include <pugixml.hpp>
#include <sodium.h>

#include <algorithm>
#include <cstring>
#include <sstream>

namespace atri::sync
{
std::string Secret(const std::string& credential, const std::string& field)
{
    const auto name = "ATRIBOX_" + (credential.empty() ? "" : credential + "_") + field;
    std::string target;
    if (!credential.empty() && (field == "USER" || field == "SECRET" || field == "PASSWORD"))
    {
        target = "AtriBox/" + credential + (field == "PASSWORD" ? "/key" : "");
    }
    return ReadCredential(target, name, field == "USER");
}

namespace
{
std::size_t Receive(char* data, std::size_t size, std::size_t count, void* context) noexcept
{
    auto& buffer = *static_cast<std::string*>(context);
    if (size != 1 || count > maxObject - buffer.size())
    {
        return 0;
    }
    try
    {
        buffer.append(data, count);
        return count;
    }
    catch (...)
    {
        return 0;
    }
}
std::size_t Send(char* data, std::size_t size, std::size_t count, void* context) noexcept
{
    auto& bytes = *static_cast<std::string_view*>(context);
    const auto n = std::min(bytes.size(), size * count);
    if (n)
    {
        std::memcpy(data, bytes.data(), n);
        bytes.remove_prefix(n);
    }
    return n;
}

std::string Sha256(std::string_view bytes)
{
    unsigned char hash[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(hash, reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size());
    char hex[2 * sizeof hash + 1];
    return sodium_bin2hex(hex, sizeof hex, hash, sizeof hash);
}

std::string_view Local(pugi::xml_node node)
{
    const std::string_view name(node.name());
    return name.substr(name.find(':') + 1);
}

class Network final : public Storage
{
  public:
    explicit Network(const Json& target)
        : kind_(target.at("kind")), url_(target.at("url")), proxy_(SyncHttpsProxy(url_)),
          options_(target.at("options")), handle_(curl_easy_init(), curl_easy_cleanup)
    {
        if (!handle_)
        {
            throw Error(8, "NETWORK_UNAVAILABLE", "无法创建网络请求", true);
        }
        const auto credential = options_.at("credential").get<std::string>();
        user_ = Secret(credential, "USER");
        secret_ = Secret(credential, "SECRET");
        ca_ = Secret(credential, "CA_FILE");
        if (user_.empty() || secret_.empty() || user_.find(':') != std::string::npos)
        {
            throw Error(5, "CREDENTIAL_REQUIRED", "请为该目标提供用户名和凭据");
        }
    }
    ~Network() override
    {
        sodium_memzero(secret_.data(), secret_.size());
    }
    Names List() override
    {
        Names result;
        if (kind_ == "sftp")
        {
            std::istringstream stream(Call(url_, "LIST"));
            for (std::string name; std::getline(stream, name);)
            {
                if (name.ends_with('\r'))
                {
                    name.pop_back();
                }
                if (name != "." && name != "..")
                {
                    result.insert(name);
                }
            }
            return result;
        }
        if (kind_ == "webdav")
        {
            const auto reply = Call(url_, "PROPFIND");
            pugi::xml_document xml;
            Require(xml.load_buffer(reply.data(), reply.size()) &&
                    Local(xml.document_element()) == "multistatus");
            bool self = false;
            for (auto response : xml.document_element().children())
            {
                if (Local(response) != "response")
                {
                    continue;
                }
                bool found = false;
                for (auto child : response.children())
                {
                    if (Local(child) == "href")
                    {
                        const std::string href = child.child_value();
                        const auto path = url_.substr(url_.find('/', 8));
                        const auto prefix = href.starts_with(url_) ? url_ : path;
                        Require(href.starts_with(prefix));
                        auto name = href.substr(prefix.size());
                        if (name.empty())
                        {
                            self = true;
                        }
                        else
                        {
                            result.insert(name);
                        }
                        found = true;
                    }
                }
                Require(found);
            }
            Require(self);
            return result;
        }
        // S3 使用路径式桶地址，列举时只接收本前缀，不能让服务端重定向凭据。
        const auto slash = url_.find('/', 8);
        const auto split = url_.find('/', slash + 1);
        Require(split != std::string::npos && split > slash + 1);
        const auto prefix = url_.substr(split + 1);
        const auto base = url_.substr(0, split + 1) + "?list-type=2&prefix=" + EncodeQuery(prefix);
        std::string token;
        std::set<std::string> seen;
        do
        {
            auto query = base;
            if (!token.empty())
            {
                Require(seen.size() < 10000 && seen.insert(token).second);
                query += "&continuation-token=" + EncodeQuery(token);
            }
            const auto reply = Call(query, "GET");
            pugi::xml_document xml;
            Require(xml.load_buffer(reply.data(), reply.size()));
            auto root = xml.child("ListBucketResult");
            Require(root && root.child("IsTruncated"));
            for (auto item : root.children("Contents"))
            {
                const std::string key = item.child_value("Key");
                Require(key.starts_with(prefix));
                if (key != prefix)
                {
                    result.insert(key.substr(prefix.size()));
                }
            }
            const std::string more = root.child_value("IsTruncated");
            Require(more == "true" || more == "false");
            token = more == "true" ? root.child_value("NextContinuationToken") : "";
            Require(more == "false" || !token.empty());
        } while (!token.empty());
        return result;
    }
    std::string Read(const std::string& name) override
    {
        return Call(url_ + EncodeQuery(name), "GET");
    }
    void Write(const std::string& name, const std::string& bytes) override
    {
        Call(url_ + EncodeQuery(name), "PUT", bytes);
    }

  private:
    std::string kind_, url_, proxy_, user_, secret_, ca_;
    Json options_;
    std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> handle_;

    template <typename T> void Set(CURLoption key, T value)
    {
        if (curl_easy_setopt(handle_.get(), key, value) != CURLE_OK)
        {
            throw Error(8, "UNSUPPORTED_TRANSPORT", "当前网络库不支持所需的传输选项");
        }
    }

    std::string Call(const std::string& url, const std::string& method, std::string_view body = "")
    {
        auto* h = handle_.get();
        curl_easy_reset(h);
        std::string response;
        Set(CURLOPT_URL, url.c_str());
        // reset 会清除连接选项，列举、上传、下载及发布后回读都要沿用本次目标的代理。
        if (!proxy_.empty())
        {
            Set(CURLOPT_PROXY, proxy_.c_str());
        }
        Set(CURLOPT_PROTOCOLS_STR, kind_ == "sftp" ? "sftp" : "https");
        Set(CURLOPT_USERNAME, user_.c_str());
        Set(CURLOPT_PASSWORD, secret_.c_str());
        Set(CURLOPT_CONNECTTIMEOUT, 12L);
        Set(CURLOPT_NOSIGNAL, 1L);
        Set(CURLOPT_LOW_SPEED_LIMIT, 1L);
        Set(CURLOPT_LOW_SPEED_TIME, 45L);
        const curl_off_t rate = options_.at("limit_kib").get<curl_off_t>() * 1024;
        Set(CURLOPT_MAX_SEND_SPEED_LARGE, rate);
        Set(CURLOPT_MAX_RECV_SPEED_LARGE, rate);
        Set(CURLOPT_WRITEFUNCTION, Receive);
        Set(CURLOPT_WRITEDATA, &response);
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(nullptr, curl_slist_free_all);
        auto header = [&](const std::string& value)
        {
            auto* next = curl_slist_append(headers.get(), value.c_str());
            if (!next)
            {
                throw Error(9, "OUT_OF_MEMORY", "无法构造请求");
            }
            headers.release();
            headers.reset(next);
        };
        if (kind_ == "sftp")
        {
            auto pin = options_.at("host_key").get<std::string>();
            if (pin.size() == 43)
            {
                pin += '=';
            }
            Set(CURLOPT_SSH_HOST_PUBLIC_KEY_SHA256, pin.c_str());
            Set(CURLOPT_SSH_AUTH_TYPES, static_cast<long>(CURLSSH_AUTH_PASSWORD));
            if (method == "LIST")
            {
                Set(CURLOPT_DIRLISTONLY, 1L);
            }
        }
        else
        {
#ifdef _WIN32
            Set(CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA));
#endif
            if (!ca_.empty())
            {
                Set(CURLOPT_CAINFO, ca_.c_str());
            }
            if (kind_ == "s3")
            {
                const auto provider = "aws:amz:" + options_.at("region").get<std::string>() + ":s3";
                Set(CURLOPT_AWS_SIGV4, provider.c_str());
                header("x-amz-content-sha256: " + Sha256(body));
            }
            if (method == "PROPFIND")
            {
                Set(CURLOPT_CUSTOMREQUEST, "PROPFIND");
                header("Depth: 1");
            }
            if (method == "PUT")
            {
                header("Expect:");
                header("Content-Type: application/octet-stream");
            }
            Set(CURLOPT_HTTPHEADER, headers.get());
        }
        if (method == "PUT")
        {
            Set(CURLOPT_UPLOAD, 1L);
            Set(CURLOPT_READFUNCTION, Send);
            Set(CURLOPT_READDATA, &body);
            Set(CURLOPT_INFILESIZE_LARGE, static_cast<curl_off_t>(body.size()));
        }
        const auto code = curl_easy_perform(h);
        // 在处理超时、鉴权失败和回读补偿前取值，保留已经传输的请求和响应体。
        if (traffic)
        {
            curl_off_t sent = 0, received = 0;
            if (curl_easy_getinfo(h, CURLINFO_SIZE_UPLOAD_T, &sent) == CURLE_OK &&
                curl_easy_getinfo(h, CURLINFO_SIZE_DOWNLOAD_T, &received) == CURLE_OK && sent >= 0 &&
                received >= 0)
            {
                traffic->uploaded += sent;
                traffic->downloaded += received;
            }
            else
            {
                traffic->measured = false;
            }
        }
        long status = 0;
        curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &status);
        // CONNECT 的响应来自代理，不能把 407 或隧道拒绝当作同步目标的密码错误。
        long tunnel = 0;
        curl_easy_getinfo(h, CURLINFO_HTTP_CONNECTCODE, &tunnel);
        if (code == CURLE_COULDNT_RESOLVE_PROXY)
        {
            throw Error(8, "REMOTE_PROXY_UNRESOLVED", ProxyHint("REMOTE_PROXY_UNRESOLVED"), true);
        }
        if (tunnel == 407 || status == 407)
        {
            throw Error(5, "REMOTE_PROXY_AUTH_REQUIRED", ProxyHint("REMOTE_PROXY_AUTH_REQUIRED"));
        }
        if (tunnel >= 300 || code == CURLE_PROXY)
        {
            throw Error(8, "REMOTE_PROXY_TUNNEL_FAILED", ProxyHint("REMOTE_PROXY_TUNNEL_FAILED"),
                        tunnel == 0 || tunnel == 429 || tunnel >= 500);
        }
        if (code == CURLE_LOGIN_DENIED || status == 401 || status == 403 ||
            code == CURLE_PEER_FAILED_VERIFICATION)
        {
            throw Error(5, "REMOTE_AUTH_FAILED", "目标认证失败，请检查凭据、证书或 SSH 主机指纹");
        }
        if (code != CURLE_OK || (kind_ != "sftp" && (status < 200 || status >= 300)))
        {
            throw Error(8, "REMOTE_UNAVAILABLE",
                        "目标传输失败，检查连接和目录权限（" + std::to_string(code) + "/" +
                            std::to_string(status) + "）",
                        code != CURLE_OK || status == 429 || status >= 500);
        }
        return response;
    }
};
} // namespace

std::unique_ptr<Storage> OpenNetwork(const Json& target)
{
    if (!CurlReady() || sodium_init() < 0)
    {
        throw Error(8, "NETWORK_UNAVAILABLE", "无法初始化网络传输");
    }
    return std::make_unique<Network>(target);
}
} // namespace atri::sync
