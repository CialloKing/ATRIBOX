#pragma once

#include "application/library.hpp"

#include <stop_token>
#include <utility>

template <typename Work>
auto ForVisibleGame(const atri::Library& library, const atri::Metadata& info, std::stop_token stop, Work work)
{
    // 请求可能要在线程池中排队。到实际发送时再校验，返回时也不把旧资料交给已变化的窗口。
    return [library, id = info.game_id, revision = info.revision, stop,
            work = std::move(work)]() -> decltype(work())
    {
        const auto current = library.Show(id, revision);
        if (const auto* error = std::get_if<atri::Error>(&current))
        {
            return *error;
        }
        if (stop.stop_requested())
        {
            return atri::Error(6, "CANCELLED", "已取消查询");
        }
        auto result = work();
        const auto after = library.Show(id, revision);
        if (const auto* error = std::get_if<atri::Error>(&after))
        {
            return *error;
        }
        return result;
    };
}
