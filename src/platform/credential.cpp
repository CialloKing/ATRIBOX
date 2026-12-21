#include "platform/credential.hpp"
#include "core/path.hpp"
#include "core/result.hpp"

#ifdef _WIN32
#include "platform/windows.hpp"
#include <wincred.h>
#endif

#include <cstdlib>
#include <memory>

namespace atri
{
std::string ReadCredential([[maybe_unused]] const std::string& target, const std::string& name,
                           [[maybe_unused]] bool username)
{
#ifdef _WIN32
    if (!target.empty())
    {
        PCREDENTIALW raw = nullptr;
        const auto label = FromUtf8(target);
        if (CredReadW(label.c_str(), CRED_TYPE_GENERIC, 0, &raw))
        {
            std::unique_ptr<CREDENTIALW, decltype(&CredFree)> saved(raw, CredFree);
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
} // namespace atri
