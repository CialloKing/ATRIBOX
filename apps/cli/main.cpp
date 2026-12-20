#include "application/profile.hpp"
#include "commands.hpp"
#include "core/path.hpp"
#include <algorithm>
#include <iostream>

namespace
{
using namespace atri;
using namespace atri::cli;
namespace fs = std::filesystem;
int Failure(const Error& error, bool json)
{
    if (!json)
    {
        std::cerr << error.code << "  " << error.message << '\n';
        return error.exit_code;
    }
    Json response;
    response["schema_version"] = 1;
    response["ok"] = false;
    response["error"]["code"] = error.code;
    response["error"]["message"] = error.message;
    response["error"]["retryable"] = error.retryable;
    std::cout << response.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
    return error.exit_code;
}

int Success(Json data, bool json)
{
    if (data.is_object() && data.contains("items") && data.contains("failed") && data.at("failed") != 0)
    {
        const auto& items = data.at("items");
        const bool partial = data.at("failed") != items.size();
        const int code = partial ? 12 : items.front().at("error").at("exit_code").get<int>();
        Json response;
        response["schema_version"] = 1;
        response["ok"] = false;
        auto& failure = response["error"];
        failure["code"] = partial ? "PARTIAL_SUCCESS" : "BATCH_FAILED";
        failure["message"] = "一个或多个目标失败，请查看逐项结果";
        failure["retryable"] =
            std::ranges::any_of(items,
                                [](const Json& item)
                                {
                                    return !item.at("ok") && item.at("error").at("retryable");
                                });
        failure["details"] = std::move(data);
        std::cout << response.dump(json ? -1 : 2) << '\n';
        return code;
    }
    if (!json)
    {
        if (data.is_array() && (data.empty() || data.front().contains("status")))
        {
            for (const auto& item : data)
            {
                std::cout << item.at("id").get<std::string>() << '\t' << item.at("status").get<std::string>()
                          << '\t' << item.at("title").get<std::string>() << '\n';
            }
        }
        else
        {
            std::cout << data.dump(2) << '\n';
        }
        return 0;
    }
    Json response;
    response["schema_version"] = 1;
    response["ok"] = true;
    if (data.is_array())
    {
        response["meta"]["count"] = data.size();
        response["meta"]["next_cursor"] = nullptr;
    }
    response["data"] = std::move(data);
    std::cout << response.dump() << '\n';
    return 0;
}

int Run(CLI::App& app, int argc, char** argv)
{
    bool json = false;
    std::string dataDir, operation;
    app.require_subcommand(1, 1)->fallthrough();
    app.add_flag("--json", json, "输出 UTF-8 JSON");
    const auto* dataOption = app.add_option("--data-dir", dataDir, "本地数据目录");
    auto* version = app.add_subcommand("version", "查看版本");
    auto* agent = app.add_subcommand("agent", "自动化能力")->require_subcommand(1, 1);
    auto* capabilities = agent->add_subcommand("capabilities", "列出当前已实现的操作");

    auto* schema = app.add_subcommand("schema", "查询机器接口")->require_subcommand(1, 1);
    auto* schemas = schema->add_subcommand("list", "列出操作定义");
    auto* detail = schema->add_subcommand("show", "查询一项操作的 JSON Schema");
    detail->add_option("--operation", operation)->required();
    Command command;
    RegisterOperations(app, command);
    const auto catalog = Catalog(app);
    app.parse(argc, argv);
    if (*version || *capabilities || *schema)
    {
        Json result;
        result["version"] = ATRIBOX_VERSION;
        result["cli_schema_version"] = 1;
        result["agent_api_version"] = 1;
        if (*schemas)
        {
            return Success(catalog, json);
        }
        if (*detail)
        {
            return Success(Definition(catalog, operation), json);
        }
        if (*capabilities)
        {
            result["operations"] = Json::array();
            for (const auto& [name, spec] : catalog.items())
            {
                result["operations"].push_back(name);
            }
        }
        return Success(std::move(result), json);
    }
    std::optional<fs::path> requested;
    if (dataOption->count())
    {
        requested = FromUtf8(dataDir);
    }
    const auto directory = Unwrap(DataDirectory(requested));
    Library library(directory / "atri.db");
    return Success(command(library), json);
}
} // namespace

int main(int argc, char** argv)
{
    CLI::App app("AtriBox 离线游戏库", "atribox-cli");
    argv = app.ensure_utf8(argv);
    // 参数解析未完成时也要给调用者返回可解析的错误。
    const bool json = std::find(argv + 1, argv + argc, std::string_view("--json")) != argv + argc;
    try
    {
        return Run(app, argc, argv);
    }
    catch (const CLI::ParseError& e)
    {
        if (e.get_exit_code() == 0)
        {
            return app.exit(e);
        }
        return Failure(atri::Error(2, "INVALID_ARGUMENT", e.what()), json);
    }
    catch (const atri::Error& e)
    {
        return Failure(e, json);
    }
    catch (const std::filesystem::filesystem_error&)
    {
        return Failure(atri::Error(9, "FILE_ACCESS_FAILED", "无法访问数据目录"), json);
    }
    catch (const std::exception& e)
    {
        return Failure(atri::Error(1, "INTERNAL_ERROR", e.what()), json);
    }
}
