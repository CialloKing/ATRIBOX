#include "runtime.hpp"

#include "application/backups.hpp"
#include "application/tasks.hpp"
#include "core/path.hpp"
#include "database/database.hpp"
#include "sync/repository.hpp"
#include <algorithm>
#include <ranges>

namespace atri::cli
{
namespace
{
[[noreturn]] void Invalid()
{
    throw Error(2, "INVALID_ARGUMENT", "请按 schema show 中的定义传入参数");
}

void Validate(const Json& spec, const Json& args)
{
    const auto& schema = spec.at("input_schema");
    const auto& properties = schema.at("properties");
    if (!args.is_object())
    {
        Invalid();
    }
    for (const auto& required : schema.at("required"))
    {
        if (!args.contains(required.get<std::string>()))
        {
            Invalid();
        }
    }
    for (const auto& [key, value] : args.items())
    {
        if (!properties.contains(key))
        {
            Invalid();
        }
        const auto& type = properties.at(key).at("type");
        const auto valid = [](const Json& part)
        {
            return part.is_string() && part != "" &&
                   part.get_ref<const std::string&>().find('\0') == std::string::npos;
        };
        if ((type == "string" && !valid(value)) || (type == "boolean" && !value.is_boolean()) ||
            (type == "integer" && !value.is_number_integer()) ||
            (type == "array" && (!value.is_array() || value.empty() || !std::ranges::all_of(value, valid))))
        {
            Invalid();
        }
    }
    if (args.value("dry_run", false) && args.value("yes", false))
    {
        Invalid();
    }
}
} // namespace

void RegisterControls(CLI::App& app)
{
    auto* agent = app.add_subcommand("agent", "授权与审计")->require_subcommand(1, 1);
    agent->add_subcommand("capabilities", "列出可用操作");
    auto* grant = agent->add_subcommand("grant", "签发有期限的助手凭据");
    grant->add_option("--operation", "允许的操作，可重复")->expected(1, -1)->required();
    grant->add_option("--game", "限制作品 ID");
    grant->add_option("--root", "限制本机目录");
    grant->add_option("--remote", "限制同步目标");
    grant->add_option("--ttl", "有效秒数，默认 3600")->type_name("INT")->check(CLI::Range(1, 2592000));
    grant->add_flag("--preapprove", "允许在限定范围内预先批准计划");
    grant->add_flag("--yes");
    agent->add_subcommand("grants", "查看凭据范围，不返回令牌");
    agent->add_subcommand("plans", "查看有效计划与预览内容");
    agent->add_subcommand("audit", "查看脱敏审计");
    auto* revoke = agent->add_subcommand("revoke", "撤销凭据");
    auto* approve = agent->add_subcommand("approve", "批准一次性计划");
    auto* deny = agent->add_subcommand("deny", "拒绝计划");
    auto* undo = agent->add_subcommand("undo", "按审计 ID 撤销未被再次修改的作品或手工字段");
    const auto bind = [](CLI::App* sub)
    {
        sub->add_option("--id")->required();
        sub->add_flag("--yes");
    };
    bind(revoke);
    bind(approve);
    bind(deny);
    bind(undo);
    auto* tasks = app.add_subcommand("task", "后台任务")->require_subcommand(1, 1);
    tasks->add_subcommand("list", "查看任务概况");
    tasks->add_subcommand("get", "查看进度和逐项结果")->add_option("--id")->required();
    tasks->add_subcommand("pause", "当前项完成后暂停")->add_option("--id")->required();
    tasks->add_subcommand("resume", "恢复暂停或中断的任务")->add_option("--id")->required();
    tasks->add_subcommand("cancel", "取消剩余项")->add_option("--id")->required();
    tasks->add_subcommand("retry", "只重试失败项")->add_option("--id")->required();
    tasks->add_subcommand("work")->group("")->add_option("--id")->required();
    auto* doctor = app.add_subcommand("doctor", "只读诊断")->require_subcommand(1, 1);
    auto* run = doctor->add_subcommand("run", "检查档案、安装实例和快照，返回修复建议");
    run->add_flag("--full", "校验存档对象内容");
    run->add_option("--remote", "显式检查同步目标");
    auto* database = app.add_subcommand("database", "本机数据库备份和恢复")->require_subcommand(1, 1);
    database->add_subcommand("list", "列出备份，不打开活动数据库");
    database->add_subcommand("backup", "创建并校验数据库备份")
        ->add_flag("--before-upgrade", "作为升级前副本保留最近三份，默认手动永久保留");
    auto* restore = database->add_subcommand("restore", "验证备份并恢复到新档案，撤销旧授权");
    restore->add_option("--id", "database list 返回的备份 ID")->required();
    restore->add_option("--output", "尚不存在的新档案目录")->required();
    restore->add_flag("--dry-run", "只验证来源和目标");
    restore->add_flag("--yes", "确认创建恢复后的档案");
    auto* events = app.add_subcommand("events", "订阅档案事件")->require_subcommand(1, 1);
    auto* list = events->add_subcommand("list", "读取一页事件");
    auto* subscribe = events->add_subcommand("subscribe", "持续以 JSONL 输出事件");
    const auto range = [](CLI::App* sub)
    {
        sub->add_option("--after", "上次收到的 sequence")->type_name("INT")->check(CLI::NonNegativeNumber);
        sub->add_option("--kind", "仅返回指定事件");
    };
    range(list);
    range(subscribe);
}

automation::Identity Runtime::User() const
{
    return automation::Identify(library, source, token);
}

Json Runtime::Visible() const
{
    const auto user = User();
    auto visible = Json::object();
    for (const auto& [name, spec] : catalog.items())
    {
        if (user.Allows(spec))
        {
            auto& item = visible[name] = spec;
            if (!user.Owner())
            {
                // 工具发现应给出当前身份实际需要的参数，避免助手凭本机用户的可选项发起写入。
                auto& schema = item["input_schema"];
                auto& properties = schema["properties"];
                auto& required = schema["required"];
                if (properties.contains("if_revision") && name != "collection.add" &&
                    name != "collection.drop" && std::ranges::find(required, "if_revision") == required.end())
                {
                    required.push_back("if_revision");
                }
                if (name == "collection.list" && !user.scope.value("game", "").empty())
                {
                    required.push_back("game");
                }
                if (name == "game.launch" || name == "sync.run")
                {
                    required.push_back("installation");
                }
                if (name == "sync.run")
                {
                    item["description"] = "按已授权安装实例的版本同步游戏时间或存档";
                    for (const auto* field : {"selection", "game", "collection", "edition"})
                    {
                        properties.erase(field);
                    }
                }
                if (name == "library.scan")
                {
                    properties.erase("all_steam_libraries");
                }
                if (name == "game.add" && user.scope.value("root", "").empty())
                {
                    properties.erase("executable");
                    properties.erase("steam_app_id");
                }
                if (name == "doctor.run")
                {
                    if (user.actor == "reader")
                    {
                        properties.erase("full");
                    }
                    if (!user.scope.contains("remote_id"))
                    {
                        properties.erase("remote");
                    }
                }
                item["async"] = spec.at("async") && user.Allows(catalog.at("task.get"));
            }
        }
    }
    return visible;
}

Json Runtime::Submit(const Json& requests, const std::string& key) const
{
    const auto user = User();
    if (!user.Allows(catalog.at("task.get")))
    {
        throw Error(5, "PERMISSION_DENIED", "异步提交需要 task.get 权限");
    }
    for (const auto& input : requests)
    {
        if (!input.is_object() || !input.contains("operation") || !input.at("operation").is_string())
        {
            Invalid();
        }
        const auto& spec = Definition(catalog, input.at("operation").get_ref<const std::string&>());
        if (!user.Allows(spec) || !spec.at("async"))
        {
            throw Error(5, "PERMISSION_DENIED", "任务中包含不可托管的操作");
        }
        Validate(spec, input.value("arguments", Json::object()));
        for (const auto& [name, value] : input.items())
        {
            if (name != "operation" && name != "arguments" && name != "request_id" &&
                name != "idempotency_key" && name != "approval" && name != "fields" && name != "limit" &&
                name != "cursor" && name != "sort" && name != "filter")
            {
                Invalid();
            }
        }
    }
    return automation::Submit(library, user, requests, key,
                              [&](const std::string& id)
                              {
                                  Start(id);
                              });
}

Reply Runtime::Call(const Json& input, const std::string& task) const
{
    auto id = NewId();
    auto run = [&]() -> Reply
    {
        if (!input.is_object() || !input.contains("operation"))
        {
            Invalid();
        }
        if (input.value("async", false))
        {
            auto item = input;
            item.erase("async");
            id = input.value("request_id", id);
            auto items = Json::array();
            items.push_back(std::move(item));
            return Success(Submit(items, input.value("idempotency_key", "")));
        }
        for (const auto& [key, value] : input.items())
        {
            if (key == "arguments" || key == "async")
            {
                continue;
            }
            if (key == "limit" && value.is_number_integer() && value > 0 && value <= 10000)
            {
                continue;
            }
            if (!value.is_string() || value == "" || value.get_ref<const std::string&>().size() > 1024 ||
                (key != "operation" && key != "request_id" && key != "idempotency_key" && key != "approval" &&
                 key != "cursor" && key != "sort" && key != "filter" && key != "fields"))
            {
                Invalid();
            }
        }
        id = input.value("request_id", id);
        const auto name = input.at("operation").get<std::string>();
        const auto& spec = Definition(catalog, name);
        const auto user = User();
        automation::Request request(name, input.value("arguments", Json::object()), id,
                                    input.value("idempotency_key", ""), input.value("approval", ""), task);
        if (user.Allows(spec))
        {
            Validate(spec, request.arguments);
        }
        if (!spec.at("read_only") &&
            (input.contains("cursor") || input.contains("sort") || input.contains("filter") ||
             input.contains("fields") || input.contains("limit")))
        {
            Invalid();
        }
        LibraryView view;
        auto output = input;
        if (input.contains("fields"))
        {
            // 每个请求只拆分一次，字段校验与每行投影共用同一份列表。
            auto& fields = output["fields"] = Json::array();
            for (const auto key : input.at("fields").get_ref<const std::string&>() | std::views::split(','))
            {
                fields.push_back(std::string(key.begin(), key.end()));
            }
        }
        view.game = user.scope.value("game", "");
        if (user.Allows(spec) && (name == "game.list" || name == "game.search"))
        {
            PrepareGameQuery(view, output);
        }
        auto result = automation::Execute(
            library, user, spec, request,
            [&](const Json& args) -> Json
            {
                if (name.starts_with("task."))
                {
                    return automation::Task(library, user, name, args.value("id", ""),
                                            [&](const std::string& job)
                                            {
                                                Start(job);
                                            });
                }
                if (name.starts_with("agent."))
                {
                    return automation::Manage(library, user, catalog, request);
                }
                if (name.starts_with("database."))
                {
                    const DatabaseBackups backups(library.File());
                    if (name == "database.list")
                    {
                        return Unwrap(backups.List());
                    }
                    if (name == "database.backup")
                    {
                        return Unwrap(backups.Create(args.value("before_upgrade", false)));
                    }
                    return Unwrap(backups.Restore(args.at("id"),
                                                  FromUtf8(args.at("output").get<std::string>()),
                                                  args.value("dry_run", false), args.value("yes", false)));
                }
                if (name == "doctor.run")
                {
                    if (user.actor == "reader" && (args.contains("remote") || args.value("full", false)))
                    {
                        throw Error(5, "PERMISSION_DENIED", "深度检查或远端检查需要授权");
                    }
                    return automation::Diagnose(library, user.scope.value("game", ""),
                                                args.value("full", false), args.value("remote", ""),
                                                user.scope.value("remote_id", ""));
                }
                if (name.starts_with("events."))
                {
                    return automation::Events(library, user, args.value("after", std::int64_t(0)),
                                              args.value("kind", ""));
                }
                return Dispatch(library, spec, args, view);
            });
        if (name == "doctor.run" && result.contains("exit_code"))
        {
            // 档案打不开时仍保留原错误码，脚本可从 details 读取只读修复建议。
            const auto& issue = result.at("issues").front();
            auto failure = Failure(
                Error(result.at("exit_code"), issue.at("code"), result.at("message"), issue.at("retryable")));
            failure.body["error"]["details"] = std::move(result);
            return failure;
        }
        return Success(std::move(result), output);
    };
    Reply reply;
    try
    {
        reply = run();
    }
    catch (const Error& error)
    {
        reply = Failure(error);
    }
    catch (const Json::exception&)
    {
        reply = Failure(Error(2, "INVALID_ARGUMENT", "请求结构或字段类型无效"));
    }
    catch (const std::filesystem::filesystem_error&)
    {
        reply = Failure(Error(9, "FILE_ACCESS_FAILED", "无法访问文件或目录"));
    }
    catch (const std::exception&)
    {
        reply = Failure(Error(1, "INTERNAL_ERROR", "操作未能完成"));
    }
    reply.body["request_id"] = id;
    if (input.contains("operation") && input.at("operation") == "game.update")
    {
        // 错误也只回显调用者提供的作品 UUID，不为补齐失败结果额外查询作品。
        reply.body["retryable"] = reply.code != 0 && reply.body.at("error").at("retryable").get<bool>();
        if (input.contains("arguments") && input.at("arguments").contains("id"))
        {
            const auto& object = input.at("arguments").at("id");
            if (object.is_string() && sync::Identifier(object.get_ref<const std::string&>()))
            {
                reply.body["object_id"] = object;
            }
        }
    }
    return reply;
}
} // namespace atri::cli
