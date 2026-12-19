#pragma once

#include "application/library.hpp"

#include <CLI/CLI.hpp>
#include <nlohmann/json.hpp>

#include <functional>

namespace atri::cli
{
using Json = nlohmann::json;
using Command = std::function<Json(const Library&)>;

template <typename T> T Unwrap(Result<T> result)
{
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw *error;
    }
    return std::get<T>(std::move(result));
}

void RegisterMetadata(CLI::App& app, Command& command);
} // namespace atri::cli
