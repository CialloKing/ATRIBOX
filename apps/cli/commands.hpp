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

template <class Options> void BindCommand(CLI::App* sub, std::shared_ptr<Options> options, Command& command)
{
    sub->callback(
        [options, sub, &command]
        {
            command = [options, sub](const Library& library)
            {
                return options->Run(library, sub->get_name());
            };
        });
}

CLI::App* AddOperation(CLI::App* group, const std::string& verb);
void RegisterOperations(CLI::App& app, Command& command, const LibraryView& view = LibraryView());
Json Catalog(const CLI::App& app);
const Json& Definition(const Json& catalog, const std::string& name);
Json Arguments(const CLI::App& sub);
Json Dispatch(const Library& library, const Json& spec, const Json& args, const LibraryView& view);
void RegisterLibrary(CLI::App& app, Command& command, const LibraryView& view);
void PrepareGameQuery(LibraryView& view, Json& options);
void RegisterMetadata(CLI::App& app, Command& command);
void RegisterSessions(CLI::App& app, Command& command);
void RegisterSaves(CLI::App& app, Command& command);
void RegisterJournal(CLI::App& app, Command& command);
void RegisterSync(CLI::App& app, Command& command);
} // namespace atri::cli
