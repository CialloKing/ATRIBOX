#include "sync/cipher.hpp"

#include "application/store.hpp"
#include "core/content.hpp"
#include "core/formats.hpp"
#include "core/path.hpp"
#include "platform/remote.hpp"
#include <sodium.h>

namespace atri
{
namespace
{
namespace fs = std::filesystem;
constexpr auto nonceSize = crypto_aead_xchacha20poly1305_ietf_NPUBBYTES;
constexpr auto overhead = nonceSize + crypto_aead_xchacha20poly1305_ietf_ABYTES;
constexpr auto keySize = crypto_aead_xchacha20poly1305_ietf_KEYBYTES;
constexpr auto saltSize = crypto_pwhash_SALTBYTES;
constexpr std::string_view envelope = "AtriBox-Key-1\n";
constexpr std::string_view rescue = "AtriBox-Recovery-1\n";

void Ready()
{
    if (sodium_init() < 0)
    {
        throw Error(11, "CRYPTO_UNAVAILABLE", "无法初始化客户端加密");
    }
}

struct Wipe
{
    std::string& value;
    ~Wipe()
    {
        sodium_memzero(value.data(), value.size());
    }
};

std::string Random(std::size_t n)
{
    std::string data(n, '\0');
    randombytes_buf(data.data(), n);
    return data;
}

auto Bytes(std::string_view s)
{
    return reinterpret_cast<const unsigned char*>(s.data());
}

std::string Seal(const std::string& key, std::string_view context, std::string_view data)
{
    auto result = Random(nonceSize);
    result.resize(data.size() + overhead);
    if (crypto_aead_xchacha20poly1305_ietf_encrypt(
            reinterpret_cast<unsigned char*>(result.data() + nonceSize), nullptr, Bytes(data), data.size(),
            Bytes(context), context.size(), nullptr, Bytes(result), Bytes(key)) != 0)
    {
        throw Error(11, "ENCRYPT_FAILED", "加密失败，已停止发布");
    }
    return result;
}

[[noreturn]] void WrongKey()
{
    throw sync::UnlockError(11, "AUTHENTICATION_FAILED", "密钥、密码或认证内容不匹配，已停止操作。");
}

std::string Unseal(const std::string& key, std::string_view context, std::string_view data)
{
    if (data.size() < overhead)
    {
        WrongKey();
    }
    std::string result(data.size() - overhead, '\0');
    if (crypto_aead_xchacha20poly1305_ietf_decrypt(
            reinterpret_cast<unsigned char*>(result.data()), nullptr, nullptr, Bytes(data) + nonceSize,
            data.size() - nonceSize, Bytes(context), context.size(), Bytes(data), Bytes(key)) != 0)
    {
        WrongKey();
    }
    return result;
}

std::string PasswordKey(std::string password, std::string_view salt, bool unlocking = false)
{
    Wipe guard(password);
    if (password.empty())
    {
        if (unlocking)
        {
            throw sync::UnlockError(5, "PASSWORD_REQUIRED", "请通过系统凭据或环境变量提供解锁密码。");
        }
        throw Error(5, "PASSWORD_REQUIRED", "请通过系统凭据或指定的环境变量提供解锁密码");
    }
    // v1 固定 Argon2id 参数，不让输入文件决定内存或迭代上限。
    std::string key(keySize, '\0');
    if (crypto_pwhash(reinterpret_cast<unsigned char*>(key.data()), key.size(), password.data(),
                      password.size(), Bytes(salt), 2, 64 * 1024 * 1024, crypto_pwhash_ALG_ARGON2ID13) != 0)
    {
        throw Error(9, "KEY_DERIVATION_FAILED", "内存不足，无法派生密钥");
    }
    return key;
}

std::string KeyBytes(const fs::path& path)
{
    try
    {
        storage::CheckLocalDatabase(path);
        return sync::ReadFileBytes(path, 512);
    }
    catch (const Error& error)
    {
        if (error.code != "INVALID_OBJECT" && error.code != "READ_FAILED")
        {
            throw;
        }
    }
    catch (const fs::filesystem_error&)
    {
        // 不把可能含用户名的系统路径传给 CLI、桌面或代理。
    }
    throw sync::UnlockError(9, "KEY_FILE_FAILED", "本机密钥文件缺失或无法读取。");
}

std::string Unlock(const fs::path& path, const std::string& credential)
{
    auto file = KeyBytes(path);
    Wipe clean(file);
    if (file.starts_with(rescue) && file.size() == rescue.size() + keySize)
    {
        return file.substr(rescue.size());
    }
    if (!file.starts_with(envelope) || file.size() != envelope.size() + saltSize + overhead + keySize)
    {
        WrongKey();
    }
    auto key = PasswordKey(sync::Secret(credential, "PASSWORD"),
                           std::string_view(file).substr(envelope.size(), saltSize), true);
    Wipe guard(key);
    return Unseal(key, envelope, std::string_view(file).substr(envelope.size() + saltSize));
}
} // namespace

Result<Sync::Json> Sync::Key(const fs::path& output, const fs::path& recovery, const fs::path& source,
                             bool confirmed)
{
    if (!confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请确认密钥文件将保存在受保护的本地目录");
    }
    try
    {
        Ready();
        CheckPath(output);
        storage::CheckLocalDatabase(output);
        if (source.empty())
        {
            CheckPath(recovery);
            storage::CheckLocalDatabase(recovery);
            if (fs::exists(recovery) || storage::PathKey(output) == storage::PathKey(recovery))
            {
                return Error(2, "INVALID_KEY_PATH", "请提供两个不同且不存在的本地文件");
            }
        }
        auto key = source.empty() ? Random(keySize) : Unlock(source, "");
        Wipe clean(key);
        const auto salt = Random(saltSize);
        auto derived = PasswordKey(sync::Secret("", source.empty() ? "PASSWORD" : "NEW_PASSWORD"), salt);
        Wipe guard(derived);
        sync::WriteNew(output, std::string(envelope) + salt + Seal(derived, envelope, key));
        if (source.empty())
        {
            auto copy = std::string(rescue) + key;
            Wipe erase(copy);
            sync::WriteNew(recovery, copy);
        }
        Json result;
        result["recovery_exported"] = source.empty();
        result["key_version"] = 1;
        return result;
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "KEY_FILE_FAILED", "无法访问本地密钥文件");
    }
}

namespace sync
{
Error UnlockError(int status, const char* code, const char* reason)
{
    return Error(status, code,
                 std::string(reason) + "请使用原密钥文件和密码，或用独立恢复文件执行 remote rekey。"
                                       "所有解锁材料均丢失后无法恢复加密数据。");
}

bool KeyMaterial(std::string_view bytes)
{
    return bytes.starts_with(envelope) || bytes.starts_with(rescue);
}

Cipher::Cipher(const Json& options, const std::string& modules) : policy_(options.at("encrypt"))
{
    Ready();
    if (!Encrypted(policy_, modules))
    {
        policy_ = "none";
    }
    if (policy_ != "none")
    {
        key_ = Unlock(FromUtf8(options.at("key_file")), options.at("credential"));
    }
}
Cipher::~Cipher()
{
    sodium_memzero(key_.data(), key_.size());
}

bool Cipher::Enabled(const std::string& domain) const
{
    return Encrypted(policy_, domain);
}

bool Encrypted(std::string_view mode, std::string_view domain)
{
    if (domain == "all")
    {
        return mode != "none";
    }
    if (domain == "both")
    {
        return Encrypted(mode, "sessions") || Encrypted(mode, "saves");
    }
    if (mode.ends_with(",library"))
    {
        if (domain == "library")
        {
            return true;
        }
        mode.remove_suffix(8);
    }
    return mode == "all" || mode == domain ||
           (mode == "sessions,saves" && (domain == "sessions" || domain == "saves")) ||
           (mode == "files" && (domain == "saves" || domain == "game"));
}

std::string Cipher::Identity(const std::string& repository, const std::string& scope) const
{
    const auto text = "atribox/" + std::to_string(sync_protocol_version) + "/" + repository + "/" + scope;
    if (key_.empty())
    {
        return Digest(text);
    }
    unsigned char mac[crypto_generichash_BYTES];
    crypto_generichash(mac, sizeof mac, Bytes(text), text.size(), Bytes(key_), key_.size());
    char hex[sizeof mac * 2 + 1];
    return sodium_bin2hex(hex, sizeof hex, mac, sizeof mac);
}

std::string Cipher::Encode(const std::string& domain, const std::string& context,
                           const std::string& data) const
{
    return Enabled(domain) ? Seal(key_, domain + "/" + context, data) : data;
}
std::string Cipher::Decode(const std::string& domain, const std::string& context,
                           const std::string& data) const
{
    return Enabled(domain) ? Unseal(key_, domain + "/" + context, data) : data;
}
} // namespace sync
} // namespace atri
