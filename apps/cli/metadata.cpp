#include "application/sources.hpp"
#include "commands.hpp"

namespace atri::cli
{
namespace
{
Json Describe(const Metadata& info)
{
    Json result;
    result["game_id"] = info.game_id;
    result["revision"] = info.revision;
    result["external_ids"] = info.external_ids;
    result["alternatives"] = info.alternatives;
    result["fields"] = Json::object();
    for (const auto& [field, entry] : info.fields)
    {
        auto& value = result["fields"][field];
        value["value"] = entry.value;
        value["source"] = entry.source;
        value["locked"] = entry.locked;
    }
    return result;
}

Json Describe(const Subject& subject)
{
    Json result;
    result["source"] = subject.source;
    result["external_id"] = subject.external_id;
    result["fields"] = subject.fields;
    return result;
}

struct Options
{
    std::string id, source, query, externalId, field;
    std::optional<std::string> value;
    std::optional<std::int64_t> revision;
    bool preview = false;
    bool confirmed = false;
    bool unlock = false;

    Json Run(const Library& library, const std::string& action) const
    {
        if (action == "search")
        {
            auto matches = Json::array();
            for (const auto& entry : Unwrap(SearchSubjects(source, query)))
            {
                matches.push_back(Describe(entry));
            }
            return matches;
        }
        if (action == "set")
        {
            if (!value && !unlock)
            {
                throw Error(2, "INVALID_ARGUMENT", "请指定 --value 或 --unlock");
            }
            return Describe(Unwrap(library.EditField(id, field, value, *revision)));
        }
        const auto current = Unwrap(library.GetMetadata(id));
        if (action == "show")
        {
            return Describe(current);
        }
        if (!preview && (!confirmed || !revision))
        {
            throw Error(6, "CONFIRMATION_REQUIRED", "请用 --dry-run 预览，再传入 --yes 和 --if-revision");
        }
        if (revision && *revision != current.revision)
        {
            throw Error(7, "REVISION_CONFLICT", "作品已变更，请重新读取并确认");
        }
        auto target = externalId;
        if (action == "refresh")
        {
            if (!current.external_ids.contains(source))
            {
                throw Error(3, "BINDING_NOT_FOUND", "尚未关联该来源");
            }
            target = current.external_ids.at(source);
        }
        const auto subject = Unwrap(FetchSubject(source, target));
        if (preview)
        {
            auto result = Describe(current);
            result["candidate"] = Describe(subject);
            result["dry_run"] = true;
            return result;
        }
        return Describe(Unwrap(library.ApplySubject(id, subject, current.revision, confirmed)));
    }
};
} // namespace

void RegisterMetadata(CLI::App& app, Command& command)
{
    auto* group = app.add_subcommand("metadata", "查询公开条目和维护本地资料")->require_subcommand(1, 1);
    auto args = std::make_shared<Options>();
    auto* search = group->add_subcommand("search", "联网检索，不写入本地档案");
    search->add_option("--query", args->query)->required();
    auto* show = group->add_subcommand("show", "离线查看来源、锁定和有效字段");
    auto* bind = group->add_subcommand("bind", "按外部 ID 预览或确认关联");
    bind->add_option("--external-id", args->externalId)->required();
    auto* refresh = group->add_subcommand("refresh", "按已有的关联刷新");
    auto* edit = group->add_subcommand("set", "修改并锁定一个字段，或解除锁定");
    edit->add_option("--field", args->field)->required();
    auto* value = edit->add_option("--value", args->value);
    edit->add_flag("--unlock", args->unlock)->excludes(value);
    std::string sources;
    for (const auto& provider : MetadataSources())
    {
        if (!sources.empty())
        {
            sources += " / ";
        }
        sources += provider.key;
    }
    for (auto* sub : group->get_subcommands(nullptr))
    {
        if (sub != search)
        {
            sub->add_option("--id", args->id)->required();
        }
        if (sub != show && sub != edit)
        {
            sub->add_option("--source", args->source, sources)->required();
        }
        if (sub != show && sub != search)
        {
            sub->add_option("--if-revision", args->revision)
                ->check(CLI::PositiveNumber)
                ->required(sub == edit);
        }
        if (sub == refresh || sub == bind)
        {
            auto* dry = sub->add_flag("--dry-run", args->preview);
            sub->add_flag("--yes", args->confirmed)->excludes(dry);
        }
        BindCommand(sub, args, command);
    }
}
} // namespace atri::cli
