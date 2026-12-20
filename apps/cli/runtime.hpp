#pragma once

#include "application/automation.hpp"
#include "commands.hpp"

namespace atri::cli
{
struct Reply
{
    int code;
    Json body;
};

struct Runtime
{
    Library library;
    Json catalog;
    std::string source;
    std::string token;

    automation::Identity User() const;
    Json Visible() const;
    void Start(const std::string& id) const;
    Json Submit(const Json& requests, const std::string& key) const;
    Reply Call(const Json& input, const std::string& task = "") const;
};

int Serve(Runtime& runtime);
void RegisterControls(CLI::App& app);
Reply Failure(const Error& error);
Reply Success(Json data, const Json& options = Json::object());
int Print(const Reply& reply, bool json, bool lines, bool quiet);
} // namespace atri::cli
