#include "sync/library.hpp"
#include "core/content.hpp"

#include <algorithm>

namespace atri::sync
{
namespace
{
std::string EventId(const std::string& field, const Json& event)
{
    return Digest(field + "\n" + event.dump());
}
} // namespace

void FieldHistory::Add(const std::string& field, const Json& event)
{
    const auto& parents = event.at("parents");
    Require(event.size() == 2 && parents.is_array() && !event.at("value").is_null());
    for (const auto& id : parents)
    {
        Require(ValidDigest(id));
        parents_.insert(id.get<std::string>());
    }
    // 以内容和已观察到的共同版本去重。加密重传即使产生新的批次也不增加逻辑事件。
    values_.emplace(EventId(field, event), event.at("value"));
}

void FieldHistory::Merge(LibraryPlan& plan, const std::string& field, const Json& local,
                         const std::string& choice, bool upload, bool download) const
{
    Names tips;
    for (const auto& [id, value] : values_)
    {
        if (!parents_.contains(id))
        {
            tips.insert(id);
        }
    }
    auto& previous = plan.heads[field];
    const auto known = [&](const std::string& id)
    {
        return values_.contains(id);
    };
    Require(std::ranges::all_of(parents_, known) && std::ranges::all_of(previous, known));
    Require(values_.empty() || !tips.empty());
    const auto publish = [&](const Json& value, const Names& parents)
    {
        auto& event = plan.upload[field];
        event["parents"] = parents;
        event["value"] = value;
        previous = Names{EventId(field, event)};
    };
    const auto receive = [&](const Json& value)
    {
        if (value != local)
        {
            plan.download[field] = value;
        }
        previous = tips;
    };
    const auto allEqual = [&](const Names& ids, const Json& value)
    {
        return std::ranges::all_of(ids,
                                   [&](const auto& id)
                                   {
                                       return values_.at(id) == value;
                                   });
    };
    const bool dirty = previous.empty() ? !local.is_null() : !allEqual(previous, local);
    const bool same = !tips.empty() && allEqual(tips, values_.at(*tips.begin()));
    if (same && values_.at(*tips.begin()) == local)
    {
        previous = tips;
    }
    else if (tips == previous && dirty && !local.is_null())
    {
        if (upload)
        {
            publish(local, tips);
        }
    }
    else if (same && !dirty)
    {
        if (download)
        {
            receive(values_.at(*tips.begin()));
        }
    }
    else if (!tips.empty())
    {
        Records alternatives;
        for (const auto& id : tips)
        {
            alternatives[id] = values_.at(id);
        }
        if (!local.is_null())
        {
            alternatives["local"] = local;
        }
        if (choice.empty())
        {
            // 未决字段保留在原位置。其他字段仍可独立确认，不推进冲突字段的本机基线。
            plan.conflicts[field] = std::move(alternatives);
            return;
        }
        if (!alternatives.contains(choice))
        {
            throw Error(7, "PLAN_CHANGED", "所选字段版本已变化，请重新预览");
        }
        const auto& selected = alternatives.at(choice);
        const bool write = !allEqual(tips, selected);
        if ((write && !upload) || (selected != local && !download))
        {
            throw Error(5, "ROUTE_DENIED", "当前方向不允许应用所选字段版本");
        }
        receive(selected);
        if (write)
        {
            publish(selected, tips);
        }
        return;
    }
    if (!choice.empty())
    {
        throw Error(7, "PLAN_CHANGED", "字段已无冲突，请重新预览");
    }
}
} // namespace atri::sync
