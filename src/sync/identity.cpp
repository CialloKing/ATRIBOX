#include "sync/identity.hpp"

#include "application/metadata.hpp"
#include "core/content.hpp"
#include "core/formats.hpp"

#include <algorithm>
#include <limits>
#include <set>

namespace atri::sync
{
namespace
{
void Label(const Json& value, bool optional = false)
{
    const auto& text = value.get_ref<const std::string&>();
    Require(text.size() <= 2048 && (optional || text.find_first_not_of(" \t\r\n") != text.npos) &&
            text.find('\0') == text.npos && text.find('\\') == text.npos && !text.starts_with('/') &&
            text.find(":/") == text.npos);
}

void Validate(const Json& document)
{
    Require(document.at("schema_version") == 1 && Identifier(document.at("game_id")));
    const auto& ids = document.at("external_ids");
    Require(ids.is_object());
    if (document.contains("edition_id"))
    {
        const auto& fingerprints = document.at("fingerprints");
        Require(document.size() == 7 && Identifier(document.at("edition_id")) &&
                document.at("save_compatibility_id") == document.at("edition_id") &&
                (ids.empty() || (ids.size() == 1 && ValidExternalId("steam", ids.at("steam_appid")))) &&
                fingerprints.is_array() && fingerprints.size() <= 32);
        Label(document.at("name"));
        for (const auto& fingerprint : fingerprints)
        {
            Require(fingerprint.size() == 3 && fingerprint.at("algorithm") == "blake3" &&
                    fingerprint.at("size").is_number_unsigned() && ValidDigest(fingerprint.at("digest")));
        }
        return;
    }
    Require(document.size() == 9 && Timestamp(document.at("created_at")));
    Label(document.at("title"));
    Label(document.at("original_title"), true);
    Label(document.at("release_date"), true);
    const auto labels = [](const Json& values)
    {
        Require(values.is_array() && values.size() <= 128);
        for (const auto& value : values)
        {
            Label(value);
        }
    };
    labels(document.at("aliases"));
    labels(document.at("developer"));
    for (const auto& [source, values] : ids.items())
    {
        Require(values.is_array() && values.size() == 1 &&
                ValidExternalId(source == "kungal" ? "nextmoe" : source, values.front()) &&
                source != "nextmoe");
    }
}

void Append(Json& values, const Json& value)
{
    if (std::find(values.begin(), values.end(), value) == values.end())
    {
        values.push_back(value);
    }
}
} // namespace

void CheckProtocol(const Json& document)
{
    if (document.at("protocol_version") != sync_protocol_version)
    {
        throw Error(11, "UNSUPPORTED_SYNC_PROTOCOL", "仅支持同步协议 v2，请保留旧目标并登记新的空目标");
    }
}

std::string IdentityPath(const Json& document)
{
    const auto base = "games/" + document.at("game_id").get<std::string>() + "/";
    return base + (document.contains("edition_id")
                       ? "editions/" + document.at("edition_id").get<std::string>() + ".json"
                       : "identity.json");
}

namespace
{
void Combine(Json& identity, const Json& more)
{
    // 已确认的外部 ID 只补缺，不用另一个站点的匹配掩盖同来源矛盾。
    for (const auto& [source, value] : more.at("external_ids").items())
    {
        auto& ids = identity.at("external_ids");
        if (ids.contains(source) && ids.at(source) != value)
        {
            throw Error(7, "IDENTITY_CONFLICT", "作品或版本的外部标识矛盾，请核对资料关联");
        }
        ids[source] = value;
    }
    if (identity.contains("edition_id"))
    {
        for (const auto& fp : more.at("fingerprints"))
        {
            if (identity.at("fingerprints").size() < 32)
            {
                Append(identity.at("fingerprints"), fp);
            }
        }
        return;
    }
    auto& aliases = identity.at("aliases");
    const auto alias = [&](const Json& text)
    {
        if (text != "" && text != identity.at("title") && text != identity.at("original_title") &&
            aliases.size() < 128)
        {
            Append(aliases, text);
        }
    };
    if (identity.at("original_title") == "")
    {
        identity["original_title"] = more.at("original_title");
    }
    alias(more.at("title"));
    alias(more.at("original_title"));
    for (const auto& text : more.at("aliases"))
    {
        alias(text);
    }
    if (identity.at("developer").empty())
    {
        identity["developer"] = more.at("developer");
    }
    if (identity.at("release_date") == "")
    {
        identity["release_date"] = more.at("release_date");
    }
}

} // namespace

void AddIdentity(Main& main, const Json& document)
{
    Validate(document);
    const auto game = document.at("game_id").get<std::string>();
    // 不可变批次可能多次携带同一身份。版本归属和兼容组不可借此改变。
    const bool release = document.contains("edition_id");
    const auto id = release ? document.at("edition_id").get<std::string>() : game;
    if (release)
    {
        const auto [owner, added] = main.editions.emplace(id, game);
        Require(added || owner->second == game);
    }
    auto [it, added] = (release ? main.releases : main.identities).emplace(id, document);
    if (!added && document != it->second)
    {
        Combine(it->second, document);
    }
}

void ValidateIdentities(const Main& main)
{
    std::set<std::string> owners;
    for (const auto& [edition, game] : main.editions)
    {
        Require(main.identities.contains(game) && main.releases.contains(edition));
        const auto& ids = main.releases.at(edition).at("external_ids");
        if (ids.contains("steam_appid"))
        {
            Require(main.identities.at(game).at("external_ids").at("steam").front() == ids.at("steam_appid"));
        }
        owners.insert(game);
    }
    Require(owners.size() == main.identities.size());
}

void ResolveMerges(Main& main)
{
    // 撤销引用具体的合并事件，顺序与时钟均不影响结果。原版本、会话和快照保持不变。
    std::set<std::string> cancelled;
    for (const auto& [id, row] : main.merges)
    {
        Require(row.at("schema_version") == 1 && row.at("merge_id") == id && Timestamp(row.at("created_at")));
        if (row.contains("undo_of"))
        {
            const auto undo = row.at("undo_of").get<std::string>();
            Require(row.size() == 4 && main.merges.contains(undo) &&
                    !main.merges.at(undo).contains("undo_of") && cancelled.insert(undo).second);
        }
        else
        {
            const auto from = row.at("source_game_id").get<std::string>();
            const auto to = row.at("target_game_id").get<std::string>();
            Require(row.size() == 6 && row.at("reason") == "confirmed_same_work" && from != to &&
                    main.identities.contains(from) && main.identities.contains(to));
        }
    }
    Index edges;
    for (const auto& [id, row] : main.merges)
    {
        if (!row.contains("undo_of") && !cancelled.contains(id))
        {
            Require(edges
                        .emplace(row.at("source_game_id").get<std::string>(),
                                 row.at("target_game_id").get<std::string>())
                        .second);
        }
    }
    main.canonical.clear();
    for (const auto& [id, game] : main.identities)
    {
        auto root = id;
        std::set<std::string> visited;
        while (edges.contains(root) && !main.canonical.contains(root))
        {
            Require(visited.insert(root).second);
            root = edges.at(root);
        }
        if (main.canonical.contains(root))
        {
            root = main.canonical.at(root);
        }
        main.canonical[id] = root;
        for (const auto& other : visited)
        {
            main.canonical[other] = root;
        }
    }
}

void DescribeIdentities(const Main& main, Json& result)
{
    result["protocol_version"] = sync_protocol_version;
    result["identities"] = main.identities;
    result["releases"] = main.releases;
    result["editions"] = main.editions;
    result["sessions"] = main.sessions.size();
    result["merges"] = main.merges;
    result["canonical_games"] = main.canonical;
    auto& totals = result["playtime"] = Json::object();
    for (const auto& [id, game] : main.identities)
    {
        if (main.canonical.at(id) == id)
        {
            totals[id]["elapsed_ms"] = 0;
            totals[id]["sessions"] = 0;
        }
    }
    for (const auto& [id, row] : main.sessions)
    {
        const auto& last = row.at("versions").back();
        if (last.at("state") != "deleted")
        {
            const auto& owner = main.editions.at(row.at("edition_id").get<std::string>());
            auto& total = totals.at(main.canonical.at(owner));
            const auto ms = last.at("elapsed_ms").get<std::int64_t>();
            auto& duration = total.at("elapsed_ms").get_ref<Json::number_integer_t&>();
            Require(ms <= std::numeric_limits<std::int64_t>::max() - duration);
            duration += ms;
            ++total.at("sessions").get_ref<Json::number_integer_t&>();
        }
    }
}
} // namespace atri::sync
