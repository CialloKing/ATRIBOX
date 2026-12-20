#pragma once

#include "core/result.hpp"

#include <memory>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace atri::win
{
using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
inline Handle Own(HANDLE raw)
{
    return Handle(raw == INVALID_HANDLE_VALUE ? nullptr : raw, CloseHandle);
}

inline std::vector<unsigned char> User(HANDLE process)
{
    HANDLE raw = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &raw))
    {
        throw Error(5, "IDENTITY_UNAVAILABLE", "无法确认进程用户");
    }
    auto token = Own(raw);
    DWORD length = 0;
    GetTokenInformation(raw, TokenUser, nullptr, 0, &length);
    std::vector<unsigned char> owner(length);
    if (!GetTokenInformation(raw, TokenUser, owner.data(), length, &length))
    {
        throw Error(5, "IDENTITY_UNAVAILABLE", "无法确认用户标识");
    }
    return owner;
}

inline PSID Sid(const std::vector<unsigned char>& owner)
{
    return reinterpret_cast<const TOKEN_USER*>(owner.data())->User.Sid;
}

inline bool IsCurrentUser(HANDLE process)
{
    static const auto caller = User(GetCurrentProcess());
    return EqualSid(Sid(caller), Sid(User(process))) != FALSE;
}
} // namespace atri::win
