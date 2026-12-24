#include "application/profile.hpp"
#include "application/tasks.hpp"
#include "core/formats.hpp"
#include "core/path.hpp"
#include "database/database.hpp"
#include "platform/remote.hpp"
#include "runtime.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace
{
using namespace atri;
using namespace atri::cli;
namespace fs = std::filesystem;

std::string Credential()
{
    const auto token = sync::Secret("", "AGENT_TOKEN");
    // 凭据不应随游戏、Git 或计时进程的环境继续传递。
#ifdef _WIN32
    _putenv_s("ATRIBOX_AGENT_TOKEN", "");
#else
    unsetenv("ATRIBOX_AGENT_TOKEN");
#endif
    return token;
}

Json VersionInfo()
{
    Json info;
    info["version"] = ATRIBOX_VERSION;
    info["database_schema_version"] = DatabaseSchemaId();
    info["sync_protocol_version"] = sync_protocol_version;
    info["snapshot_schema_version"] = snapshot_schema_version;
    info["cli_schema_version"] = cli_schema_version;
    info["agent_api_version"] = agent_api_version;
    return info;
}

int Run(CLI::App& app, int argc, char** argv)
{
    bool json = false, lines = false, quiet = false, verbose = false, batchInput = false;
    bool previewBatch = false;
    std::string dataDir, operation;
    int timeout = 0;
    bool wait = false;
    bool async = false;
    auto* background = app.add_flag("--async", async, "提交为持久化后台任务");
    app.require_subcommand(1, 1)->fallthrough();
    app.add_flag("--json", json, "输出 UTF-8 JSON");
    app.add_flag("--jsonl", lines, "逐行输出 JSON");
    app.add_flag("--quiet", quiet, "省略普通成功输出");
    app.add_flag("--verbose", verbose, "在标准错误输出请求 ID");
    app.add_flag("--non-interactive", "不等待交互确认");
    app.add_flag("--wait", wait, "配合 task get 等待任务收尾");
    app.add_option("--timeout", timeout, "等待任务或订阅事件的时限，单位秒")->check(CLI::PositiveNumber);
    const auto* directory = app.add_option("--data-dir,--profile", dataDir, "本地档案目录");
    auto* version = app.add_subcommand("version", "查看版本");
    auto* schema = app.add_subcommand("schema", "查询机器接口")->require_subcommand(1, 1);
    auto* schemas = schema->add_subcommand("list", "列出操作定义");
    auto* detail = schema->add_subcommand("show", "查询一项操作的 JSON Schema");
    detail->add_option("--operation", operation)->required();
    auto* batch = app.add_subcommand("batch", "逐项执行请求")->require_subcommand(1, 1);
    auto* run = batch->add_subcommand("run", "从标准输入读取 JSONL 请求");
    run->add_flag("--stdin", batchInput)->required();
    run->add_flag("--dry-run", previewBatch, "逐项预览，不支持预览的操作报错")->excludes(background);
    Json options = Json::object();
    std::vector<CLI::Option*> controls;
    controls.push_back(app.add_option("--fields", "逗号分隔的结果字段"));
    controls.push_back(app.add_option("--filter", "列表字段精确匹配 field=value"));
    controls.push_back(app.add_option("--sort", "列表排序字段，前缀 - 降序"));
    controls.push_back(app.add_option("--cursor", "上一页的 next_cursor"));
    controls.push_back(app.add_option("--request-id", "跟踪本次请求"));
    controls.push_back(app.add_option("--idempotency-key", "同一写入重试时复用"));
    controls.push_back(app.add_option("--approval", "助手使用已批准的 plan_id"));
    auto* limit = app.add_option("--limit", "每页 1 至 10000 项")->check(CLI::Range(1, 10000));
    auto* mcp = app.add_subcommand("mcp", "本地 MCP")->require_subcommand(1, 1);
    mcp->add_subcommand("serve", "通过标准输入输出提供 MCP");
    RegisterControls(app);
    Command command;
    RegisterOperations(app, command);
    app.parse(argc, argv);
    auto output = [&](const Reply& reply)
    {
        if (verbose && reply.body.contains("request_id"))
        {
            std::cerr << "request_id=" << reply.body.at("request_id").dump() << '\n';
        }
        return Print(reply, json, lines, quiet);
    };
    if (*version)
    {
        return output(Success(VersionInfo()));
    }
    std::optional<fs::path> selected;
    if (directory->count())
    {
        selected = FromUtf8(dataDir);
    }
    Runtime runtime(Library(Unwrap(DataDirectory(selected)) / "atri.db"), Catalog(app), "cli", Credential());
    if (*mcp)
    {
        return Serve(runtime);
    }
    if (*schema || *app.get_subcommand("agent")->get_subcommand("capabilities"))
    {
        const auto visible = runtime.Visible();
        if (*schemas)
        {
            return output(Success(visible));
        }
        if (*detail)
        {
            return output(Success(Definition(visible, operation)));
        }
        auto info = VersionInfo();
        info["operations"] = Json::array();
        for (const auto& [name, spec] : visible.items())
        {
            info["operations"].push_back(name);
        }
        return output(Success(info));
    }
    for (const auto* opt : controls)
    {
        if (opt->count())
        {
            auto key = opt->get_lnames().front();
            std::ranges::replace(key, '-', '_');
            options[key] = opt->as<std::string>();
        }
    }
    if (limit->count())
    {
        options["limit"] = limit->as<int>();
    }
    if (batchInput)
    {
        Json data;
        auto& items = data["items"] = Json::array();
        int failed = 0;
        for (std::string line; std::getline(std::cin, line);)
        {
            auto input = Json::parse(line, nullptr, false);
            if (previewBatch && input.is_object())
            {
                // 整批预览不可由某一行降级为写入或转交后台。未注册 dry_run 的操作会被参数校验拒绝。
                input.erase("async");
                if (!input.contains("arguments") || input.at("arguments").is_object())
                {
                    input["arguments"]["dry_run"] = true;
                }
            }
            if (!async && options.contains("idempotency_key") && input.is_object() &&
                !input.contains("idempotency_key"))
            {
                input["idempotency_key"] =
                    options.at("idempotency_key").get<std::string>() + "/" + std::to_string(items.size());
            }
            if (async)
            {
                items.push_back(input);
                continue;
            }
            const bool control = input.is_object() && input.contains("operation") &&
                                 input.at("operation").is_string() &&
                                 (input.at("operation").get<std::string>().starts_with("agent.") ||
                                  input.at("operation").get<std::string>().starts_with("database.") ||
                                  input.at("operation").get<std::string>().starts_with("privacy."));
            auto reply = control ? Failure(Error(5, "PERMISSION_DENIED", "本机管理操作不接受批量输入"))
                                 : runtime.Call(input);
            failed += reply.code != 0;
            if (lines)
            {
                std::cout << reply.body.dump() << std::endl;
            }
            items.push_back(std::move(reply.body));
        }
        if (async)
        {
            return output(Success(runtime.Submit(items, options.value("idempotency_key", ""))));
        }
        data["failed"] = failed;
        const auto result = Success(std::move(data));
        return lines ? result.code : output(result);
    }
    const auto* group = app.get_subcommands().front();
    const auto* sub = group->get_subcommands().front();
    const auto name = group->get_name() + "." + sub->get_name();
    options["operation"] = name;
    options["arguments"] = Arguments(*sub);
    if (name == "task.work")
    {
        const auto id = options.at("arguments").at("id").get<std::string>();
        automation::Work(runtime.library, runtime.User(), id,
                         [&](const Json& item)
                         {
                             return runtime.Call(item, id).body;
                         });
        return 0;
    }
    if (async)
    {
        options["async"] = true;
    }
    if (wait || (timeout && name != "events.subscribe"))
    {
        if (name != "task.get" || async || options.contains("fields"))
        {
            throw Error(2, "INVALID_ARGUMENT", "请对 task get 使用 --wait 和 --timeout");
        }
        using namespace std::chrono;
        const auto start = steady_clock::now();
        for (;;)
        {
            const auto reply = runtime.Call(options);
            if (reply.code)
            {
                return output(reply);
            }
            const auto& state = reply.body.at("data").at("state");
            if (state != "running" && state != "queued")
            {
                return output(reply);
            }
            if (timeout && steady_clock::now() - start >= seconds(timeout))
            {
                throw Error(15, "TIMEOUT", "等待超时，任务仍在后台执行", true);
            }
            std::this_thread::sleep_for(milliseconds(200));
        }
    }
    if (name == "events.subscribe")
    {
        if (options.contains("fields") || options.contains("cursor") || options.contains("sort") ||
            options.contains("filter"))
        {
            throw Error(2, "INVALID_ARGUMENT", "请用 --kind 和 --after 限制订阅");
        }
        using namespace std::chrono;
        const auto start = steady_clock::now();
        while (!timeout || steady_clock::now() - start < seconds(timeout))
        {
            const auto reply = runtime.Call(options);
            if (reply.code)
            {
                return Print(reply, true, true, false);
            }
            for (const auto& event : reply.body.at("data"))
            {
                std::cout << event.dump() << std::endl;
                options["arguments"]["after"] = event.at("sequence");
            }
            std::this_thread::sleep_for(milliseconds(250));
        }
        return 0;
    }
    return output(runtime.Call(options));
}
} // namespace

int main(int argc, char** argv)
{
    CLI::App app("ATRIBOX 离线游戏库", "atribox-cli");
    argv = app.ensure_utf8(argv);
    auto has = [&](std::string_view flag)
    {
        return std::find(argv + 1, argv + argc, flag) != argv + argc;
    };
    auto fail = [&](const atri::Error& error)
    {
        return atri::cli::Print(atri::cli::Failure(error), has("--json"), has("--jsonl"), false);
    };
    try
    {
        return Run(app, argc, argv);
    }
    catch (const CLI::Error& error)
    {
        if (!error.get_exit_code())
        {
            return app.exit(error);
        }
        return fail(atri::Error(2, "INVALID_ARGUMENT", error.what()));
    }
    catch (const atri::Error& error)
    {
        return fail(error);
    }
    catch (const std::exception&)
    {
        return fail(atri::Error(1, "INTERNAL_ERROR", "操作未能完成"));
    }
}
