#include "application/operations.hpp"
#include "application/sources.hpp"
#include "commands.hpp"
#include "core/formats.hpp"

#include <algorithm>
#include <set>

namespace atri::cli
{
namespace
{
std::string Key(const CLI::Option& option)
{
    auto key = option.get_lnames().front();
    std::ranges::replace(key, '-', '_');
    return key;
}

std::string Type(const CLI::Option& option)
{
    if (option.get_expected_max() == 0)
    {
        return "boolean";
    }
    if (option.get_expected_max() > 1)
    {
        return "array";
    }
    return option.get_type_name().find("INT") != std::string::npos ? "integer" : "string";
}

bool LocalOption(const CLI::App& sub, const CLI::Option* option)
{
    // CLI11 会把继承的档案和输出选项一起列出，不能让请求指定宿主参数。
    const auto* root = sub.get_parent()->get_parent();
    return option != sub.get_help_ptr() && root->get_option_no_throw(option->get_name()) != option;
}

Json Input(const CLI::App& sub)
{
    Json schema;
    schema["type"] = "object";
    schema["additionalProperties"] = false;
    auto& properties = schema["properties"] = Json::object();
    auto& required = schema["required"] = Json::array();
    for (const auto* opt : sub.get_options())
    {
        if (!LocalOption(sub, opt))
        {
            continue;
        }
        const auto key = Key(*opt);
        auto& field = properties[key];
        field["type"] = Type(*opt);
        if (key == "source" && sub.get_parent()->get_name() == "metadata")
        {
            for (const auto& provider : MetadataSources())
            {
                field["enum"].push_back(provider.key);
            }
        }
        if (field.at("type") == "array")
        {
            field["items"]["type"] = "string";
            field["minItems"] = 1;
        }
        if (!opt->get_description().empty())
        {
            field["description"] = opt->get_description();
        }
        if (opt->get_required())
        {
            required.push_back(key);
        }
    }
    return schema;
}

Json Output()
{
    Json output;
    output["type"] = "object";
    output["required"].push_back("ok");
    output["required"].push_back("schema_version");
    auto& properties = output["properties"];
    properties["schema_version"]["const"] = cli_schema_version;
    properties["ok"]["type"] = "boolean";
    properties["data"]["type"].push_back("object");
    properties["data"]["type"].push_back("array");
    properties["meta"]["type"] = "object";
    properties["error"]["type"] = "object";
    auto& error = properties["error"]["required"];
    error.push_back("code");
    error.push_back("message");
    error.push_back("retryable");
    return output;
}

std::string Permission(const std::string& name)
{
    if (const auto* operation = FindOperation(name))
    {
        return operation->permission;
    }
    // 新命令默认只对本机用户开放，避免注册命令时意外扩大已有授权。
    // clang-format off
    static const std::set<std::string> read =
    {
        "game.show",    "metadata.search", "session.programs", "rule.show", "rule.detect",
        "save.diff",    "remote.list",     "sync.inspect",     "doctor.run",
        "collection.list", "game.developers", "task.list", "task.get", "events.list", "agent.audit"
    };
    static const std::set<std::string> write =
    {
        "metadata.set", "session.update", "save.backup", "collection.add", "collection.drop", "review.set",
        "save.update", "task.pause",   "task.resume", "task.cancel",  "task.retry"
    };
    static const std::set<std::string> sensitive =
    {
        "save.restore", "save.recover", "sync.run", "sync.download", "rule.import", "metadata.bind",
        "metadata.refresh"
    };
    // clang-format on
    return read.contains(name)        ? "read"
           : write.contains(name)     ? "write"
           : sensitive.contains(name) ? "approval"
                                      : "owner";
}

[[noreturn]] void Invalid()
{
    throw Error(2, "INVALID_ARGUMENT", "参数与操作定义不匹配，请查看 schema show");
}
} // namespace

CLI::App* AddOperation(CLI::App* group, const std::string& verb)
{
    const auto* operation = FindOperation(group->get_name() + "." + verb);
    if (!operation)
    {
        throw Error(3, "OPERATION_NOT_FOUND", "找不到该操作");
    }
    return group->add_subcommand(verb, operation->description);
}

void RegisterOperations(CLI::App& app, Command& command, const LibraryView& view)
{
    RegisterLibrary(app, command, view);
    RegisterMetadata(app, command);
    RegisterSessions(app, command);
    RegisterSaves(app, command);
    RegisterSync(app, command);
    RegisterJournal(app, command);
}

Json Catalog(const CLI::App& app)
{
    auto catalog = Json::object();
    for (const auto* group : app.get_subcommands(nullptr))
    {
        for (const auto* sub : group->get_subcommands(nullptr))
        {
            const auto name = group->get_name() + "." + sub->get_name();
            if (name == "agent.capabilities" || name.starts_with("schema.") || name == "task.work" ||
                name == "batch.run" || name == "mcp.serve")
            {
                continue;
            }
            auto& item = catalog[name];
            item["operation"] = name;
            item["description"] = sub->get_description();
            item["input_schema"] = Input(*sub);
            item["output_schema"] = Output();
            if (name == "game.update")
            {
                auto& result = item["output_schema"]["properties"];
                result["object_id"]["type"] = "string";
                result["retryable"]["type"] = "boolean";
            }
            item["api_version"] = agent_api_version;
            item["permission"] = Permission(name);
            item["read_only"] = item.at("permission") == "read" || name == "privacy.list" ||
                                name == "database.list" || name == "daemon.status" || name == "rule.export" ||
                                name == "library.watched" || name == "sync.library-list" ||
                                name == "sync.status" || name == "agent.plans" || name == "agent.grants" ||
                                name == "events.subscribe" || name == "bangumi.status" ||
                                name == "bangumi.check" || name == "bangumi.preview" || name == "device.list";
            item["preview"] = item.at("input_schema").at("properties").contains("dry_run");
            item["requires_stopped"] = name == "save.restore" || name == "save.recover" ||
                                       name == "sync.progress" || name == "game.uninstall" ||
                                       name == "sync.restore-game" || name == "device.select";
            item["async"] =
                !name.starts_with("privacy.") && !name.starts_with("database.") && name != "stats.export" &&
                !name.starts_with("agent.") && !name.starts_with("task.") && !name.starts_with("daemon.") &&
                !name.starts_with("remote.") && !name.starts_with("events.") && name != "sync.batch" &&
                name != "sync.retry" && name != "sync.library" && name != "sync.library-list" &&
                name != "game.uninstall" && name != "sync.restore-game" && !name.starts_with("bangumi.") &&
                !name.starts_with("device.");
            item["undo"] = name == "metadata.set" || name == "game.update";
        }
    }
    return catalog;
}

const Json& Definition(const Json& catalog, const std::string& name)
{
    if (!catalog.contains(name))
    {
        throw Error(3, "OPERATION_NOT_FOUND", "找不到该操作");
    }
    return catalog.at(name);
}

Json Arguments(const CLI::App& sub)
{
    auto args = Json::object();
    for (const auto* opt : sub.get_options())
    {
        if (opt->count() == 0 || !LocalOption(sub, opt))
        {
            continue;
        }
        const auto key = Key(*opt);
        const auto type = Type(*opt);
        if (type == "boolean")
        {
            args[key] = opt->as<bool>();
        }
        else if (type == "integer")
        {
            args[key] = opt->as<std::int64_t>();
        }
        else if (type == "array")
        {
            args[key] = opt->as<std::vector<std::string>>();
        }
        else
        {
            args[key] = opt->as<std::string>();
        }
    }
    return args;
}

Json Dispatch(const Library& library, const Json& spec, const Json& args, const LibraryView& view)
{
    const auto name = spec.at("operation").get<std::string>();
    const auto& properties = spec.at("input_schema").at("properties");
    if (!args.is_object())
    {
        Invalid();
    }
    // 不经过 shell，也不允许值作为新选项参与解析。每次请求使用全新的绑定。
    const auto dot = name.find('.');
    std::vector<std::string> words;
    words.push_back(name.substr(0, dot));
    words.push_back(name.substr(dot + 1));
    for (const auto& [key, value] : args.items())
    {
        if (!properties.contains(key))
        {
            Invalid();
        }
        auto flag = "--" + key;
        std::ranges::replace(flag, '_', '-');
        const auto& type = properties.at(key).at("type");
        const auto add = [&](const Json& part)
        {
            if (!part.is_string() || part.get_ref<const std::string&>().find('\0') != std::string::npos ||
                part == "")
            {
                Invalid();
            }
            words.push_back(flag + "=" + part.get<std::string>());
        };
        if (type == "boolean" && value.is_boolean())
        {
            if (value.get<bool>())
            {
                words.push_back(flag);
            }
        }
        else if (type == "integer" && value.is_number_integer())
        {
            words.push_back(flag + "=" + value.dump());
        }
        else if (type == "array" && value.is_array() && !value.empty())
        {
            for (const auto& part : value)
            {
                add(part);
            }
        }
        else if (type == "string")
        {
            add(value);
        }
        else
        {
            Invalid();
        }
    }
    CLI::App app;
    Command command;
    RegisterOperations(app, command, view);
    std::ranges::reverse(words);
    try
    {
        app.parse(words);
    }
    catch (const CLI::Error&)
    {
        Invalid();
    }
    if (!command)
    {
        Invalid();
    }
    return command(library);
}
} // namespace atri::cli
