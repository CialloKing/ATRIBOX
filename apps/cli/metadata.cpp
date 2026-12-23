#include "application/bangumi.hpp"
#include "application/sources.hpp"
#include "commands.hpp"

#include <algorithm>

namespace atri::cli
{
namespace
{
struct BangumiOptions
{
    bool confirmed = false;
    std::string plan;
    std::vector<std::string> download, upload;
    std::int64_t user = 0;
    std::vector<std::string> fields;
    bool readOnly = false;
    Json Run(const Library& library, const std::string& action) const
    {
        if (action == "authorize")
        {
            if (fields.empty() && !readOnly)
            {
                throw Error(2, "INVALID_FIELD", "请按字段授权或明确指定 --read-only");
            }
            return Unwrap(bangumi::Authorize(library.File(), user, fields, confirmed));
        }
        if (action == "preview")
        {
            return Unwrap(bangumi::Preview(library.File()));
        }
        if (action == "apply")
        {
            bangumi::Request request;
            request.plan = plan;
            request.confirmed = confirmed;
            auto select = [&](const auto& values, const std::string& direction)
            {
                for (const auto& value : values)
                {
                    const auto colon = value.find(':');
                    if (colon == value.npos)
                    {
                        throw Error(2, "INVALID_SELECTION", "请按 作品ID:字段 指定收藏选择");
                    }
                    request.selected.emplace_back(value.substr(0, colon), value.substr(colon + 1), direction);
                }
            };
            select(download, "download");
            select(upload, "upload");
            return Unwrap(bangumi::Apply(library.File(), request));
        }
        return Unwrap(bangumi::Account(library.File(), action, confirmed));
    }
};

void RegisterBangumi(CLI::App& app, Command& command)
{
    auto* group =
        app.add_subcommand("bangumi", "当前档案的 Bangumi 账号和游戏收藏")->require_subcommand(1, 1);
    auto args = std::make_shared<BangumiOptions>();
    group->add_subcommand("status", "离线查看关联和写回授权");
    group->add_subcommand("check", "联网核对令牌和已关联账号");
    auto* authorize = group->add_subcommand("authorize", "设置允许写回的收藏字段，不会发出网络请求");
    authorize->add_option("--user-id", args->user, "已关联账号编号")->required()->check(CLI::PositiveNumber);
    auto* fields = authorize->add_option("--field", args->fields, "status、rating、tags 或 comment，可重复");
    authorize->add_flag("--read-only", args->readOnly, "撤销全部写回授权")->excludes(fields);
    authorize->add_flag("--yes", args->confirmed);
    group->add_subcommand("preview", "只读预览游戏收藏与当前档案的差异");
    auto* apply = group->add_subcommand("apply", "按预览核对并同步指定作品的收藏字段");
    apply->add_option("--plan", args->plan, "预览返回的 plan")->required();
    apply->add_option("--download", args->download, "作品ID:字段，可重复");
    apply->add_option("--upload", args->upload, "作品ID:字段，可重复，需另行授权");
    apply->add_flag("--yes", args->confirmed);
    auto* link = group->add_subcommand("link", "验证外部访问令牌并关联当前档案");
    auto* unlink = group->add_subcommand("unlink", "离线清除账号关联、同步基线和写回授权");
    link->add_flag("--yes", args->confirmed);
    unlink->add_flag("--yes", args->confirmed);
    for (auto* sub : group->get_subcommands(nullptr))
    {
        BindCommand(sub, args, command);
    }
}

void DescribeRating(Json& result, const std::string& source, const std::string& value)
{
    auto& rating = result["ratings"][source];
    rating["source"] = source == "steam" ? "metacritic" : source;
    rating["value"] = value;
    const auto maximum = RatingMaximum(source);
    rating["maximum"] = maximum ? Json(maximum) : Json(nullptr);
}

Json Describe(const Metadata& info)
{
    Json result;
    result["game_id"] = info.game_id;
    result["revision"] = info.revision;
    result["external_ids"] = info.external_ids;
    result["alternatives"] = info.alternatives;
    if (const auto it = info.alternatives.find("rating"); it != info.alternatives.end())
    {
        for (const auto& [source, value] : it->second)
        {
            if (source != "manual")
            {
                DescribeRating(result, source, value);
            }
        }
    }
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
    if (subject.fields.contains("rating"))
    {
        DescribeRating(result, subject.source, subject.fields.at("rating"));
    }
    result["references"] = subject.references;
    return result;
}

struct Options
{
    std::string id, source, query, externalId, field;
    std::optional<std::string> value;
    std::optional<std::string> refreshField;
    std::optional<std::int64_t> revision;
    bool preview = false;
    bool confirmed = false;
    bool unlock = false;
    bool reset = false;
    std::vector<std::string> also, preferred;

    Json Order(const Library& library) const
    {
        auto order = ReadSourceOrder(library.File());
        if (reset)
        {
            order = DefaultSourceOrder();
        }
        else if (!field.empty() || !preferred.empty())
        {
            if (!order.contains(field) || preferred.empty())
            {
                throw Error(2, "INVALID_SOURCE_ORDER", "请指定可调整的 --field 和 --prefer 来源");
            }
            auto remaining = DefaultSourceOrder().at(field);
            for (const auto& site : preferred)
            {
                if (!std::erase(remaining, site))
                {
                    throw Error(2, "INVALID_SOURCE_ORDER", "请检查来源标识是否重复或未注册");
                }
            }
            auto& sites = order.at(field);
            sites = preferred;
            sites.insert(sites.end(), remaining.begin(), remaining.end());
        }
        Json result;
        result["order"] = order;
        if (!id.empty())
        {
            result["merged"] = Describe(MergeMetadata(Unwrap(library.GetMetadata(id)), order));
        }
        if (confirmed)
        {
            if (!reset && preferred.empty())
            {
                throw Error(2, "INVALID_SOURCE_ORDER", "请指定要更改的字段或 --reset");
            }
            Unwrap(SaveSourceOrder(library.File(), order));
        }
        result["dry_run"] = !confirmed;
        return result;
    }

    Json Run(const Library& library, const std::string& action) const
    {
        if (action == "order")
        {
            return Order(library);
        }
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
        Fields targets;
        targets[source] = target;
        for (const auto& item : also)
        {
            const auto colon = item.find(':');
            if (colon == item.npos || !targets.emplace(item.substr(0, colon), item.substr(colon + 1)).second)
            {
                throw Error(2, "INVALID_ARGUMENT", "请按 来源:ID 指定额外条目，各站最多一个");
            }
        }
        for (auto& [site, key] : targets)
        {
            key = ParseExternalId(site, key);
            if (key.empty())
            {
                throw Error(2, "INVALID_EXTERNAL_ID", "资料来源或外部 ID 无效");
            }
            if (current.external_ids.contains(site) && current.external_ids.at(site) != key)
            {
                throw Error(7, "BINDING_CONFLICT", "该作品已关联同站其他条目");
            }
        }
        Subjects subjects;
        subjects.push_back(Unwrap(refreshField ? FetchSubjectField(source, targets.at(source), *refreshField)
                                               : FetchSubject(source, targets.at(source))));
        for (const auto& [site, key] : targets)
        {
            if (site != source)
            {
                // 上一站返回前其他入口可能已经隐藏或修订作品。
                Unwrap(library.Show(id, current.revision));
                subjects.push_back(Unwrap(FetchSubject(site, key)));
            }
        }
        Unwrap(library.Show(id, current.revision));
        if (preview)
        {
            auto result = Describe(current);
            result["candidate"] = Describe(subjects.front());
            for (const auto& subject : subjects)
            {
                result["candidates"].push_back(Describe(subject));
            }
            result["merged"] = Describe(MergeMetadata(current, ReadSourceOrder(library.File()), subjects));
            result["dry_run"] = true;
            return result;
        }
        return Describe(Unwrap(library.ApplySubjects(id, subjects, current.revision, confirmed)));
    }
};
} // namespace

void RegisterMetadata(CLI::App& app, Command& command)
{
    RegisterBangumi(app, command);
    auto* group = app.add_subcommand("metadata", "查询公开条目和维护本地资料")->require_subcommand(1, 1);
    auto args = std::make_shared<Options>();
    auto* search = group->add_subcommand("search", "联网检索，不写入本地档案");
    search->add_option("--query", args->query)->required();
    AddOperation(group, "show");
    auto* bind = group->add_subcommand("bind", "按外部 ID 预览或确认关联");
    bind->add_option("--external-id", args->externalId)->required();
    bind->add_option("--also", args->also, "额外关联的来源和 ID，例如 vndb:v27448");
    auto* order = group->add_subcommand("order", "离线查看或调整当前档案的字段来源顺序");
    order->add_option("--id", args->id, "预览此作品合并后的资料");
    auto* field = order->add_option("--field", args->field);
    auto* prefer = order->add_option("--prefer", args->preferred, "按优先顺序列出站点");
    order->add_flag("--reset", args->reset)->excludes(field)->excludes(prefer);
    auto* refresh = group->add_subcommand("refresh", "按已有的关联刷新");
    refresh->add_option("--field", args->refreshField, "仅刷新指定的一个字段，缺失时保留原资料");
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
        if (sub != search && sub != order)
        {
            sub->add_option("--id", args->id)->required();
        }
        if (sub == refresh || sub == bind || sub == search)
        {
            sub->add_option("--source", args->source, sources)->required();
        }
        if (sub == refresh || sub == bind || sub == edit)
        {
            sub->add_option("--if-revision", args->revision)
                ->check(CLI::PositiveNumber)
                ->required(sub == edit);
        }
        if (sub == refresh || sub == bind || sub == order)
        {
            auto* dry = sub->add_flag("--dry-run", args->preview);
            sub->add_flag("--yes", args->confirmed)->excludes(dry);
        }
        BindCommand(sub, args, command);
    }
}
} // namespace atri::cli
