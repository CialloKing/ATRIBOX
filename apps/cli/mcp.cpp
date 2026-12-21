#include "runtime.hpp"

#include "sync/repository.hpp"

#include <algorithm>
#include <iostream>

namespace atri::cli
{
namespace
{
struct ProtocolError
{
    int code;
    std::string message;
};

std::string ToolName(std::string op)
{
    std::ranges::replace(op, '.', '_');
    std::ranges::replace(op, '-', '_');
    return op;
}

Json Tools(const Runtime& runtime)
{
    Json result;
    auto& tools = result["tools"] = Json::array();
    const auto visible = runtime.Visible();
    for (const auto& [name, spec] : visible.items())
    {
        Json tool;
        tool["name"] = ToolName(name);
        tool["description"] = spec.at("description");
        tool["inputSchema"] = spec.at("input_schema");
        tool["outputSchema"] = spec.at("output_schema");
        auto& properties = tool["inputSchema"]["properties"];
        properties["request_id"]["type"] = "string";
        if (spec.at("read_only"))
        {
            // clang-format off
            static constexpr const char* filters[] =
            {
                "fields", "cursor", "filter", "sort"
            };
            // clang-format on
            for (const auto key : filters)
            {
                properties[key]["type"] = "string";
            }
            if (name == "game.list" || name == "game.search")
            {
                properties["sort"]["description"] =
                    "title, created_at, last_played, play_seconds, released，前缀 - 降序";
            }
            properties["limit"]["type"] = "integer";
            properties["limit"]["minimum"] = 1;
            properties["limit"]["maximum"] = 10000;
        }
        else if (!name.starts_with("task."))
        {
            properties["idempotency_key"]["type"] = "string";
        }
        if (spec.at("async") && visible.contains("task.get"))
        {
            properties["async"]["type"] = "boolean";
        }
        if (spec.at("permission") == "approval")
        {
            properties["approval"]["type"] = "string";
            tool["description"] =
                spec.at("description").get<std::string>() +
                "。先传 dry_run=true，计划获批后以相同参数、yes=true 和 approval=plan_id 执行。";
        }
        tool["annotations"]["readOnlyHint"] = spec.at("read_only");
        tool["annotations"]["destructiveHint"] = spec.at("permission") == "approval";
        tool["_meta"]["atribox/operation"] = name;
        tool["_meta"]["atribox/permission"] = spec.at("permission");
        tools.push_back(std::move(tool));
    }
    return result;
}

Json Call(const Runtime& runtime, const Json& params)
{
    const auto name = params.at("name").get<std::string>();
    auto args = params.value("arguments", Json::object());
    if (!args.is_object())
    {
        throw ProtocolError(-32602, "Invalid tool arguments");
    }
    Json input;
    for (const auto& [op, spec] : runtime.catalog.items())
    {
        if (ToolName(op) == name)
        {
            input["operation"] = op;
            break;
        }
    }
    if (!input.contains("operation"))
    {
        throw ProtocolError(-32602, "Unknown tool");
    }
    // clang-format off
    static constexpr const char* controls[] =
    {
        "async", "request_id", "idempotency_key", "approval", "fields", "limit", "filter",
        "cursor", "sort"
    };
    // clang-format on
    for (const auto key : controls)
    {
        if (args.contains(key))
        {
            input[key] = args.at(key);
            args.erase(key);
        }
    }
    input["arguments"] = std::move(args);
    auto reply = runtime.Call(input);
    Json text;
    text["type"] = "text";
    text["text"] = reply.body.dump();
    Json result;
    result["content"].push_back(std::move(text));
    result["structuredContent"] = std::move(reply.body);
    result["isError"] = reply.code != 0;
    return result;
}

struct Resource
{
    std::string path, op, argument;
};

// clang-format off
const Resource resources[] =
{
    Resource("library","game.list",""),
    Resource("diagnostics","doctor.run",""),
    Resource("tasks","task.list",""),
    Resource("games/","game.show","id"),
    Resource("sessions/","session.list","game"),
    Resource("saves/","save.list","installation"),
    Resource("tasks/","task.get","id")
};
// clang-format on

Json Resources(const Runtime& runtime, bool templates)
{
    const auto visible = runtime.Visible();
    Json result;
    auto& items = result[templates ? "resourceTemplates" : "resources"] = Json::array();
    for (const auto& resource : resources)
    {
        if (resource.argument.empty() == templates || !visible.contains(resource.op))
        {
            continue;
        }
        Json item;
        item["name"] = resource.op;
        item["mimeType"] = "application/json";
        item[templates ? "uriTemplate" : "uri"] =
            "atribox://" + resource.path + (templates ? "{" + resource.argument + "}" : "");
        items.push_back(std::move(item));
    }
    return result;
}

Json Read(const Runtime& runtime, const Json& params)
{
    const auto uri = params.at("uri").get<std::string>();
    for (const auto& resource : resources)
    {
        const auto prefix = "atribox://" + resource.path;
        if (!uri.starts_with(prefix))
        {
            continue;
        }
        const auto suffix = uri.substr(prefix.size());
        if (resource.argument.empty() ? !suffix.empty() : !sync::Identifier(suffix))
        {
            continue;
        }
        Json input;
        input["operation"] = resource.op;
        input["limit"] = 50;
        if (!resource.argument.empty())
        {
            input["arguments"][resource.argument] = suffix;
        }
        if (resource.op == "game.list")
        {
            input["fields"] = "id,title,status,revision";
        }
        const auto reply = runtime.Call(input);
        if (reply.code)
        {
            break;
        }
        Json text;
        text["uri"] = uri;
        text["mimeType"] = "application/json";
        text["text"] = reply.body.dump();
        Json result;
        result["contents"].push_back(std::move(text));
        return result;
    }
    // 不向请求者区分越权和不存在，避免通过资源 URI 枚举作品。
    throw ProtocolError(-32002, "Resource unavailable");
}

Json Handle(const Runtime& runtime, const std::string& method, const Json& params, bool& initialized)
{
    if (method == "ping")
    {
        return Json::object();
    }
    if (method == "initialize" && !initialized)
    {
        const auto requested = params.at("protocolVersion").get<std::string>();
        Json result;
        result["protocolVersion"] = requested == "2025-06-18" ? requested : "2025-11-25";
        result["serverInfo"]["name"] = "atribox";
        result["serverInfo"]["version"] = ATRIBOX_VERSION;
        result["capabilities"]["tools"] = Json::object();
        result["capabilities"]["resources"] = Json::object();
        initialized = true;
        return result;
    }
    if (!initialized)
    {
        throw ProtocolError(-32002, "Initialize first");
    }
    if (method == "tools/list")
    {
        return Tools(runtime);
    }
    if (method == "tools/call")
    {
        return Call(runtime, params);
    }
    if (method == "resources/list" || method == "resources/templates/list")
    {
        return Resources(runtime, method == "resources/templates/list");
    }
    if (method == "resources/read")
    {
        return Read(runtime, params);
    }
    throw ProtocolError(-32601, "Method not found");
}
} // namespace

int Serve(Runtime& runtime)
{
    runtime.source = "mcp";
    bool initialized = false;
    for (std::string line; std::getline(std::cin, line);)
    {
        Json response;
        response["jsonrpc"] = "2.0";
        response["id"] = nullptr;
        auto error = [&](int code, const std::string& message)
        {
            response["error"]["code"] = code;
            response["error"]["message"] = message;
        };
        try
        {
            if (line.size() > 4 * 1024 * 1024)
            {
                throw ProtocolError(-32600, "Request too large");
            }
            const auto message = Json::parse(
                line,
                [](int depth, Json::parse_event_t, Json&)
                {
                    if (depth > 64)
                    {
                        throw ProtocolError(-32600, "Request too deep");
                    }
                    return true;
                },
                false);
            if (message.is_discarded())
            {
                throw ProtocolError(-32700, "Parse error");
            }
            if (!message.is_object() || !message.contains("jsonrpc") || message.at("jsonrpc") != "2.0" ||
                !message.contains("method") || !message.at("method").is_string())
            {
                throw ProtocolError(-32600, "Invalid request");
            }
            if (!message.contains("id"))
            {
                continue;
            }
            const auto& id = message.at("id");
            if (!id.is_string() && !id.is_number_integer())
            {
                throw ProtocolError(-32600, "Invalid request id");
            }
            response["id"] = id;
            auto params = message.value("params", Json::object());
            if (!params.is_object())
            {
                throw ProtocolError(-32602, "Invalid params");
            }
            response["result"] = Handle(runtime, message.at("method"), params, initialized);
        }
        catch (const ProtocolError& e)
        {
            error(e.code, e.message);
        }
        catch (const Json::exception&)
        {
            error(-32602, "Invalid params");
        }
        catch (const Error& e)
        {
            error(-32001, e.code);
        }
        catch (const std::exception&)
        {
            error(-32603, "Internal error");
        }
        std::cout << response.dump(-1, ' ', false, Json::error_handler_t::replace) << std::endl;
        if (!std::cout)
        {
            break;
        }
    }
    return 0;
}
} // namespace atri::cli
