#pragma once

#include "core/export.hpp"

#include "application/library.hpp"

namespace atri
{
struct EditTarget
{
    std::string id;
    std::int64_t revision;
};

struct BatchChange
{
    enum class Field
    {
        Status,
        Collection,
        Tag
    };

    Field field;
    std::string value;
    bool add = true;
};

struct EditRow
{
    EditTarget target;
    std::string title;
    std::string before;
    std::string after;
    std::optional<Error> error;
};

using EditRows = std::vector<EditRow>;
ATRIBOX_API Result<EditRows> EditSelection(const Library& library, const std::vector<EditTarget>& targets,
                                           const BatchChange& change, bool preview);
} // namespace atri
