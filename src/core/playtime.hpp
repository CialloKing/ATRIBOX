#pragma once

#include <chrono>
#include <cstdint>
#include <nlohmann/json.hpp>

namespace atri
{
// 暂停位置按原始清醒毫秒数递增。修订只调整总时长，不移动休眠所在的日期。
inline bool ValidPauses(const nlohmann::json& pauses, std::int64_t original)
{
    using namespace std::chrono;
    constexpr auto limit = duration_cast<milliseconds>(days(366 * 10000)).count();
    if (!pauses.is_array() || original < 0 || original > limit)
    {
        return false;
    }
    auto remaining = limit - original;
    std::int64_t previous = 0;
    for (const auto& pause : pauses)
    {
        if (!pause.is_array() || pause.size() != 2 || !pause[0].is_number_integer() ||
            !pause[1].is_number_integer())
        {
            return false;
        }
        const auto position = pause[0].get<std::int64_t>();
        const auto length = pause[1].get<std::int64_t>();
        if (position < previous || position > original || length <= 0 || length > remaining)
        {
            return false;
        }
        previous = position;
        remaining -= length;
    }
    return true;
}
} // namespace atri
