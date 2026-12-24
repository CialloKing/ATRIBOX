#include "platform/credential.hpp"
#include "core/path.hpp"

#ifdef _WIN32
#include "platform/windows.hpp"
#include <wincred.h>
#endif

#include <cstdlib>
#include <memory>

namespace atri
{
std::string ReadCredential([[maybe_unused]] const std::string& target, const std::string& name,
                           [[maybe_unused]] bool username, bool* stored)
{
    if (stored)
    {
        *stored = false;
    }
#ifdef _WIN32
    if (!target.empty())
    {
        PCREDENTIALW raw = nullptr;
        const auto label = FromUtf8(target);
        if (CredReadW(label.c_str(), CRED_TYPE_GENERIC, 0, &raw))
        {
            if (stored)
            {
                *stored = true;
            }
            auto release = [](PCREDENTIALW credential)
            {
                if (credential->CredentialBlob)
                {
                    SecureZeroMemory(credential->CredentialBlob, credential->CredentialBlobSize);
                }
                CredFree(credential);
            };
            std::unique_ptr<CREDENTIALW, decltype(release)> saved(raw, release);
            if (username)
            {
                return raw->UserName ? Utf8(raw->UserName) : "";
            }
            if (!raw->CredentialBlob || raw->CredentialBlobSize % sizeof(wchar_t))
            {
                throw Error(5, "INVALID_CREDENTIAL", "请检查系统凭据的内容");
            }
            return Utf8(std::wstring(reinterpret_cast<wchar_t*>(raw->CredentialBlob),
                                     raw->CredentialBlobSize / sizeof(wchar_t)));
        }
    }
    if (name.empty())
    {
        return "";
    }
    wchar_t* raw = nullptr;
    std::size_t count = 0;
    if (_wdupenv_s(&raw, &count, FromUtf8(name).c_str()) != 0 || !raw)
    {
        return "";
    }
    std::unique_ptr<wchar_t, decltype(&std::free)> value(raw, std::free);
    auto result = Utf8(raw);
    SecureZeroMemory(raw, count * sizeof(wchar_t));
    return result;
#else
    const auto* value = std::getenv(name.c_str());
    return value ? value : "";
#endif
}

#ifdef _WIN32
Result<bool> WriteCredential(const std::string& target, const std::string& username, const std::string& value)
{
    auto label = FromUtf8(target).wstring();
    auto user = FromUtf8(username).wstring();
    auto secret = FromUtf8(value).wstring();
    const auto bytes = secret.size() * sizeof(wchar_t);
    // Windows 限制的是 UTF-16 字节数。不得截断后覆盖原凭据。
    if (bytes > CRED_MAX_CREDENTIAL_BLOB_SIZE)
    {
        SecureZeroMemory(secret.data(), bytes);
        return Error(5, "CREDENTIAL_TOO_LONG", "令牌超过 Windows 凭据长度限制");
    }
    CREDENTIALW credential = {};
    credential.Type = CRED_TYPE_GENERIC;
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    credential.TargetName = label.data();
    credential.UserName = user.data();
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(secret.data());
    credential.CredentialBlobSize = static_cast<DWORD>(bytes);
    const auto saved = CredWriteW(&credential, 0);
    SecureZeroMemory(secret.data(), bytes);
    if (!saved)
    {
        return Error(5, "CREDENTIAL_WRITE_FAILED", "无法保存 Windows 凭据");
    }
    return true;
}

Result<bool> DeleteCredential(const std::string& target)
{
    if (!CredDeleteW(FromUtf8(target).c_str(), CRED_TYPE_GENERIC, 0) && GetLastError() != ERROR_NOT_FOUND)
    {
        return Error(5, "CREDENTIAL_DELETE_FAILED", "无法删除 Windows 凭据");
    }
    return true;
}
#endif
} // namespace atri
