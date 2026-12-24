#include "application/oauth.hpp"
#include "application/sources/provider.hpp"
#include "platform/credential.hpp"

#include <chrono>
#include <mutex>
#include <sodium.h>
#include <system_error>

#ifdef _WIN32
#include "platform/windows.hpp"
#endif

namespace atri::oauth
{
using sources::Json;
using sources::Text;

Client Describe(Site site)
{
    if (site == Site::NextMoe)
    {
        return Client("nextmoe", "https://developer.nextmoe.dev/docs/native-app", "/callback/nextmoe", 0,
                      "openid profile catalog:read");
    }
    return Client("hikarinagi", "https://www.hikarinagi.org/developers/guide/user-flow",
                  "/callback/hikarinagi", 23481, "openid user:read catalog:read offline_access");
}

namespace
{
using Clock = std::chrono::steady_clock;

struct Session
{
    std::mutex mutex;
    std::string credential;
    std::string access;
    Clock::time_point expires;

    void Clear()
    {
        sodium_memzero(credential.data(), credential.size());
        sodium_memzero(access.data(), access.size());
        credential.clear();
        access.clear();
    }
};

Session& Current(Site site)
{
    static Session next, hikari;
    return site == Site::NextMoe ? next : hikari;
}

#ifdef _WIN32
std::string Target(Site site)
{
    return std::string("AtriBox/oauth/") + Describe(site).key;
}

// 同一用户的桌面端与 CLI 共用刷新令牌，轮换时不能让两个进程同时提交旧值。
class RotationLock
{
    win::Handle handle_;

  public:
    explicit RotationLock(Site site)
        : handle_(win::Own(CreateMutexW(nullptr, FALSE,
                                        site == Site::NextMoe ? L"Local\\ATRIBOX.OAuth.nextmoe"
                                                              : L"Local\\ATRIBOX.OAuth.hikarinagi")))
    {
        const auto result = handle_ ? WaitForSingleObject(handle_.get(), 25000) : WAIT_FAILED;
        if (result != WAIT_OBJECT_0 && result != WAIT_ABANDONED)
        {
            throw Error(8, "OAUTH_BUSY", "账号正在更新，请稍后重试", true);
        }
    }

    ~RotationLock()
    {
        ReleaseMutex(handle_.get());
    }
};
#else
struct RotationLock
{
    std::unique_lock<std::mutex> lock;
    explicit RotationLock(Site site)
    {
        static std::mutex next, hikari;
        lock = std::unique_lock(site == Site::NextMoe ? next : hikari);
    }
};
#endif

std::string Stored(Site site)
{
#ifdef _WIN32
    try
    {
        return ReadCredential(Target(site), "");
    }
    catch (const std::system_error&)
    {
        throw Error(5, "INVALID_CREDENTIAL", "无法读取账号，请退出后重新登录");
    }
#else
    auto& session = Current(site);
    const std::lock_guard lock(session.mutex);
    return session.credential;
#endif
}

bool ValidClient(const std::string& client)
{
    return !client.empty() && client.size() <= 256 &&
           client.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~") ==
               client.npos &&
           !client.starts_with("nmk_") && !client.starts_with("tgal_live_");
}

std::string ClientId(const std::string& credential)
{
    const auto split = credential.find('\n');
    if (split == credential.npos || split + 1 == credential.size() ||
        !ValidClient(credential.substr(0, split)))
    {
        throw Error(5, "INVALID_CREDENTIAL", "账号凭据无效，请退出后重新登录");
    }
    return credential.substr(0, split);
}

std::string Base64(const unsigned char* bytes, std::size_t size)
{
    constexpr int variant = sodium_base64_VARIANT_URLSAFE_NO_PADDING;
    std::string out(sodium_base64_encoded_len(size, variant), '\0');
    sodium_bin2base64(out.data(), out.size(), bytes, size, variant);
    out.pop_back();
    return out;
}

std::string Random()
{
    unsigned char bytes[32];
    randombytes_buf(bytes, sizeof(bytes));
    return Base64(bytes, sizeof(bytes));
}

std::string Redirect(Site site, std::uint16_t port)
{
    return "http://127.0.0.1:" + std::to_string(port) + Describe(site).path;
}

Error InvalidResponse()
{
    return Error(11, "INVALID_RESPONSE", "未收到有效的授权信息，请检查应用权限");
}

void Exchange(Site site, const std::string& client, std::string form, std::stop_token stop)
{
    const auto* endpoint = site == Site::NextMoe ? "https://account.nextmoe.com/api/v1/oauth/token"
                                                 : "https://id.hikarinagi.org/oidc/token";
    form += "&client_id=" + EncodeQuery(client);
    const auto started = Clock::now();
    auto result = PublicRequest(endpoint, form, std::vector<std::string>(), RequestMethod::Form);
    sodium_memzero(form.data(), form.size());
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    auto& body = std::get<std::string>(result);
    const auto reply = Json::parse(body, nullptr, false);
    sodium_memzero(body.data(), body.size());
    const auto& lifetime = sources::Field(reply, "expires_in");
    const auto& access = sources::Field(reply, "access_token");
    const auto& refresh = sources::Field(reply, "refresh_token");
    if (!access.is_string() || !refresh.is_string() || !lifetime.is_number_integer() || lifetime <= 0 ||
        lifetime > 31536000)
    {
        throw InvalidResponse();
    }
    const auto& token = access.get_ref<const std::string&>();
    const auto& renew = refresh.get_ref<const std::string&>();
    const auto type = Text(reply, "token_type");
    if (token.empty() || token.size() > 16384 ||
        token.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._~+/=") !=
            token.npos ||
        renew.empty() || renew.size() > 4096 || renew.find_first_of(" \r\n\t") != renew.npos ||
        renew.find('\0') != renew.npos ||
        (reply.contains("token_type") && type != "Bearer" && type != "bearer"))
    {
        throw InvalidResponse();
    }
    if (reply.contains("scope"))
    {
        const auto scope = " " + Text(reply, "scope") + " ";
        const bool full = site == Site::Hikarinagi && scope.find(" catalog:full ") != scope.npos;
        if ((!full && scope.find(" catalog:read ") == scope.npos) ||
            (site == Site::Hikarinagi && scope.find(" user:read ") == scope.npos))
        {
            throw Error(5, "OAUTH_SCOPE", "缺少只读权限，请核对应用设置后重新登录");
        }
    }
    // 两站刷新时都轮换令牌。只持久化新刷新令牌与公开客户端 ID，避免超出系统凭据长度。
    auto credential = client + "\n" + renew;
    if (stop.stop_requested())
    {
        throw Error(6, "CANCELLED", "已取消登录");
    }
#ifdef _WIN32
    const auto saved = WriteCredential(Target(site), Describe(site).key, credential);
    if (const auto* error = std::get_if<Error>(&saved))
    {
        throw *error;
    }
#endif
    auto& session = Current(site);
    const std::lock_guard lock(session.mutex);
    session.Clear();
    session.credential = std::move(credential);
    session.access = token;
    session.expires = started + std::chrono::seconds(lifetime.get<int>());
}
} // namespace

Result<std::string> SignedInClient(Site site)
{
    try
    {
        const auto credential = Stored(site);
        return credential.empty() ? std::string() : ClientId(credential);
    }
    catch (const Error& error)
    {
        return error;
    }
}

Result<Login> Begin(Site site, const std::string& client, std::uint16_t port)
{
    const auto provider = Describe(site);
    if (!ValidClient(client) || !port || (provider.port != 0 && port != provider.port) || sodium_init() < 0)
    {
        return Error(2, "OAUTH_CONFIG", "请检查公开客户端 ID 和回调端口");
    }
    Login login(site, client, Redirect(site, port), Random(), Random(), "");
    unsigned char digest[crypto_hash_sha256_BYTES];
    crypto_hash_sha256(digest, reinterpret_cast<const unsigned char*>(login.verifier.data()),
                       login.verifier.size());
    login.url = site == Site::NextMoe
                    ? "https://account.nextmoe.com/api/v1/oauth/authorize?"
                    : "https://id.hikarinagi.org/oidc/auth?prompt=consent&nonce=" + Random() + "&";
    login.url += "response_type=code&client_id=" + EncodeQuery(client) +
                 "&redirect_uri=" + EncodeQuery(login.redirect) + "&scope=" + EncodeQuery(provider.scopes) +
                 "&state=" + login.state +
                 "&code_challenge_method=S256&code_challenge=" + Base64(digest, sizeof(digest));
    return login;
}

Result<bool> Complete(const Login& login, const std::string& state, const std::string& code,
                      std::stop_token stop)
{
    if (state.empty() || state != login.state || code.empty() || code.size() > 4096 ||
        !ValidClient(login.client))
    {
        return Error(5, "OAUTH_CALLBACK", "登录回调无效，请重新登录");
    }
    try
    {
        const RotationLock lock(login.site);
        if (stop.stop_requested())
        {
            return Error(6, "CANCELLED", "已取消登录");
        }
        Exchange(login.site, login.client,
                 "grant_type=authorization_code&code=" + EncodeQuery(code) + "&redirect_uri=" +
                     EncodeQuery(login.redirect) + "&code_verifier=" + EncodeQuery(login.verifier),
                 stop);
        return true;
    }
    catch (const Error& error)
    {
        return error;
    }
}

Result<bool> Logout(Site site)
{
    try
    {
        const RotationLock rotation(site);
#ifdef _WIN32
        const auto removed = DeleteCredential(Target(site));
        if (const auto* error = std::get_if<Error>(&removed))
        {
            return *error;
        }
#endif
        auto& session = Current(site);
        const std::lock_guard lock(session.mutex);
        session.Clear();
        return true;
    }
    catch (const Error& error)
    {
        return error;
    }
}

std::vector<std::string> Headers(Site site)
{
    const RotationLock rotation(site);
    const auto credential = Stored(site);
    std::vector<std::string> headers;
    if (credential.empty())
    {
        return headers;
    }
    auto& session = Current(site);
    {
        const std::lock_guard lock(session.mutex);
        if (session.credential == credential && session.expires > Clock::now() + std::chrono::seconds(30))
        {
            headers.push_back("Authorization: Bearer " + session.access);
            return headers;
        }
    }
    const auto client = ClientId(credential);
    Exchange(site, client,
             "grant_type=refresh_token&refresh_token=" + EncodeQuery(credential.substr(client.size() + 1)),
             std::stop_token());
    const std::lock_guard lock(session.mutex);
    headers.push_back("Authorization: Bearer " + session.access);
    return headers;
}

Result<accounts::AccountInfo> Check(Site site)
{
    try
    {
        const auto headers = Headers(site);
        if (headers.empty())
        {
            return Error(5, "OAUTH_REQUIRED", "请先登录");
        }
        if (site == Site::NextMoe)
        {
            const auto info =
                sources::Request("https://account.nextmoe.com/api/v1/oauth/userinfo", nullptr, headers);
            const auto id = Text(info, "sub");
            if (!id.empty())
            {
                return accounts::AccountInfo(id, Text(info, "name"));
            }
        }
        else
        {
            const auto reply = sources::Request("https://api.hikarinagi.org/v4/me", nullptr, headers);
            const auto& info = reply.at("data");
            if (reply.at("success") == true && info.at("id").is_number_integer() && info.at("id") > 0)
            {
                return accounts::AccountInfo(Text(info, "id"), Text(info, "name"));
            }
        }
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const Json::exception&)
    {
    }
    return InvalidResponse();
}
} // namespace atri::oauth
