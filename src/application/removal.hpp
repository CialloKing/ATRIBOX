#pragma once

#include "core/result.hpp"

namespace atri
{
struct Removal
{
    bool preview = false;
    bool confirmed = false;
    bool propagate = false;

    void Validate() const
    {
        if (preview == confirmed)
        {
            throw Error(6, "CONFIRMATION_REQUIRED", "请选择预览或明确确认删除");
        }
    }
};
} // namespace atri
