#include "application/sources.hpp"
#include "application/store.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <set>
#include <sstream>

namespace atri
{
using namespace storage;

const std::vector<std::string>& MetadataFields()
{
    // clang-format off
    static const std::vector<std::string> names =
    {
        "name_cn", "original",   "english", "aliases",    "description", "developer", "released", "edition",
        "cover",   "background", "tags",    "characters", "cast",        "related",   "rating", "portraits"
    };
    // clang-format on
    return names;
}

// 部分站点只有年份或年月，缺失的部分排在同一时期的具体日期之前。
int storage::ReleaseDay(std::string_view date)
{
    using namespace std::chrono;
    int yearValue = 0, monthValue = 0, dayValue = 0;
    const auto number = [&](int& value)
    {
        const auto part = std::from_chars(date.data(), date.data() + date.size(), value);
        date.remove_prefix(part.ptr - date.data());
        return part.ec == std::errc();
    };
    const auto separator = [&](std::string_view suffix)
    {
        if (date.starts_with(suffix))
        {
            date.remove_prefix(suffix.size());
            return true;
        }
        if (!date.empty() && (date.front() == '-' || date.front() == '/' || date.front() == '.'))
        {
            date.remove_prefix(1);
            return true;
        }
        return false;
    };
    if (!number(yearValue) || yearValue < 1000 || yearValue > 9999)
    {
        return 0;
    }
    if (!date.empty() && date != "年")
    {
        if (!separator("年") || !number(monthValue) || monthValue < 1 || monthValue > 12)
        {
            return 0;
        }
        if (!date.empty() && date != "月")
        {
            if (!separator("月") || !number(dayValue) || dayValue < 1 || dayValue > 31 ||
                !(year(yearValue) / monthValue / dayValue).ok() ||
                (!date.empty() && date != "日" && !date.starts_with('T') && !date.starts_with(' ')))
            {
                return 0;
            }
        }
    }
    return yearValue * 10000 + monthValue * 100 + dayValue;
}

namespace
{
void PreferField(const SourceOrder& order, MetadataValue& current, const std::string& field,
                 const std::string& source, const std::string& value, bool locked)
{
    if (locked || current.source.empty() ||
        (!current.locked &&
         SourcePriority(order, field, source) > SourcePriority(order, field, current.source)))
    {
        current = MetadataValue(value, source, locked);
    }
}

Metadata ReadFields(Statement& rows, Metadata result, const SourceOrder& order)
{
    while (rows.Step())
    {
        const auto field = rows.Text(0);
        const auto source = rows.Text(1);
        const auto value = rows.Text(2);
        result.alternatives[field][source] = value;
        if (rows.Number(3))
        {
            result.fields[field] = MetadataValue(value, source, true);
        }
    }
    return MergeMetadata(std::move(result), order);
}
} // namespace

Metadata MergeMetadata(Metadata data, const SourceOrder& order, const Subjects& subjects)
{
    // 预览和持久化读取共用同一套规则。先保留锁定字段，再从各站原值重新选择。
    std::erase_if(data.fields,
                  [](const auto& entry)
                  {
                      return !entry.second.locked;
                  });
    for (const auto& subject : subjects)
    {
        data.external_ids[subject.source] = subject.external_id;
        for (const auto& [field, value] : subject.fields)
        {
            if (value.find_first_not_of(" \t\r\n") != value.npos)
            {
                data.alternatives[field][subject.source] = RequireText(value);
            }
        }
    }
    std::set<std::string> tags;
    for (const auto& [field, sources] : data.alternatives)
    {
        for (const auto& [source, value] : sources)
        {
            // 各站量表不同，不能取最大值或合成个人评分。
            if (field == "rating" && source != "manual")
            {
                continue;
            }
            if (field == "tags" && source != "manual")
            {
                std::istringstream lines(value);
                for (std::string line; std::getline(lines, line);)
                {
                    if (line.find_first_not_of(" \t\r") != line.npos)
                    {
                        tags.insert(RequireText(line));
                    }
                }
            }
            PreferField(order, data.fields[field], field, source, value, false);
        }
    }
    if (!tags.empty() && !data.fields.at("tags").locked)
    {
        auto& merged = data.fields.at("tags");
        merged = MetadataValue("", "merged");
        for (const auto& tag : tags)
        {
            merged.value += (merged.value.empty() ? "" : "\n") + tag;
        }
    }
    return data;
}

DeveloperGroups storage::ReadDevelopers(Database& db, const std::string& game)
{
    auto rows = db.Prepare(R"sql(
        SELECT m.game_id,m.source,m.value,m.locked FROM metadata_fields m
        JOIN accessible_games g ON m.game_id=g.id
        WHERE m.field='developer' AND g.deleted_at IS NULL AND (?1='' OR g.id=?1)
        ORDER BY m.game_id,m.source
    )sql");
    rows.Bind(1, game);
    const auto order = ReadSourceOrder(db.File());
    DeveloperGroups groups;
    std::string id;
    MetadataValue developer;
    const auto group = [&]
    {
        // 各站按行保存多个开发商。先选出有效字段，再按作品 ID 去重。
        std::istringstream lines(developer.value);
        for (std::string line; std::getline(lines, line);)
        {
            if (line.find_first_not_of(" \t\r") != std::string::npos)
            {
                groups[RequireText(line)].insert(id);
            }
        }
    };
    while (rows.Step())
    {
        if (id != rows.Text(0))
        {
            group();
            id = rows.Text(0);
            developer = MetadataValue();
        }
        PreferField(order, developer, "developer", rows.Text(1), rows.Text(2), rows.Number(3) != 0);
    }
    group();
    return groups;
}

Result<DeveloperGroups> Library::Developers(const std::string& game) const
{
    auto result = Invoke(file_, Access::Read,
                         [&](Database& db)
                         {
                             return ReadDevelopers(db, game);
                         });
    if (const auto* error = std::get_if<Error>(&result); error && error->code == "GAME_NOT_FOUND")
    {
        return DeveloperGroups();
    }
    return result;
}

Metadata storage::ReadMetadata(Database& db, const Game& game, const SourceOrder& order)
{
    Metadata result;
    result.game_id = game.id;
    result.revision = game.revision;
    auto ids = db.Prepare("SELECT source,external_id FROM external_ids WHERE game_id=?");
    ids.Bind(1, game.id);
    while (ids.Step())
    {
        result.external_ids.emplace(ids.Text(0), ids.Text(1));
    }
    auto rows = db.Prepare("SELECT field,source,value,locked FROM metadata_fields WHERE game_id=? "
                           "AND field<>'steam_playtime'");
    rows.Bind(1, game.id);
    return ReadFields(rows, std::move(result), order);
}

void storage::ReadDisplayFields(Database& db, Games& games, const std::string& primary,
                                const std::string& secondary, bool release, bool details)
{
    // 列表只读展示和排序依赖的字段。复用同一条语句，避免逐部加载简介、角色和站点 ID。
    auto rows = db.Prepare("SELECT field,source,value,locked FROM metadata_fields "
                           "WHERE game_id=?1 AND field IN (?2,?3,?4,?5,?6)");
    const auto order = ReadSourceOrder(db.File());
    rows.Bind(2, primary);
    rows.Bind(3, secondary);
    rows.Bind(4, release ? "released" : "");
    rows.Bind(5, details ? "developer" : "");
    rows.Bind(6, details ? "rating" : "");
    for (auto& game : games)
    {
        rows.Bind(1, game.id);
        const auto metadata = ReadFields(rows, Metadata(), order);
        rows.Reset();
        const auto text = [&](const std::string& field) -> const std::string&
        {
            const auto it = metadata.fields.find(field);
            return it == metadata.fields.end() ? game.title : it->second.value;
        };
        if (details)
        {
            if (metadata.fields.contains("developer"))
            {
                game.developer = text("developer");
            }
            if (metadata.fields.contains("rating"))
            {
                game.rating = text("rating");
            }
        }
        if (release && metadata.fields.contains("released"))
        {
            game.release_day = ReleaseDay(text("released"));
        }
        if (!primary.empty() || !secondary.empty())
        {
            game.display_title = text(primary);
            if (!secondary.empty() && text(secondary) != game.display_title)
            {
                game.subtitle = text(secondary);
            }
        }
    }
}

void storage::StoreField(Database& db, const std::string& game, const std::string& field,
                         const std::string& source, const std::string& value, bool locked)
{
    const auto& names = MetadataFields();
    if (std::ranges::find(names, field) == names.end() || value.size() > 1024 * 1024)
    {
        throw Error(2, "INVALID_FIELD", "未知资料字段或内容过长");
    }
    auto save = db.Prepare(
        "INSERT INTO metadata_fields(game_id,field,source,value,locked) VALUES(?,?,?,?,?) "
        "ON CONFLICT(game_id,field,source) DO UPDATE SET value=excluded.value,locked=excluded.locked "
        "WHERE value<>excluded.value OR locked<>excluded.locked");
    save.Bind(1, game);
    save.Bind(2, field);
    save.Bind(3, source);
    save.Bind(4, RequireText(value));
    save.Bind(5, locked);
    save.Step();
}

namespace
{
template <class Write>
Result<Metadata> Modify(const std::filesystem::path& file, const std::string& id, std::int64_t revision,
                        Write write)
{
    return Invoke(file, Access::Write,
                  [&](Database& db)
                  {
                      Transaction transaction(db);
                      auto game = Find(db, id, revision);
                      const auto before = db.Changes();
                      write(db, game.id);
                      if (db.Changes() != before)
                      {
                          Touch(db, game.id);
                          ++game.revision;
                      }
                      auto result = ReadMetadata(db, game, ReadSourceOrder(file));
                      transaction.Commit();
                      return result;
                  });
}
} // namespace

Result<Metadata> Library::GetMetadata(const std::string& id) const
{
    return Invoke(file_, Access::Read,
                  [&](Database& db)
                  {
                      Transaction transaction(db, Access::Read);
                      auto result = ReadMetadata(db, Find(db, id), ReadSourceOrder(file_));
                      transaction.Commit();
                      return result;
                  });
}

std::optional<Error> storage::ValidateSubjects(const Subjects& subjects)
{
    std::set<std::string> sites;
    for (const auto& subject : subjects)
    {
        if (!ValidExternalId(subject.source, subject.external_id))
        {
            return Error(2, "INVALID_EXTERNAL_ID", "资料来源或外部 ID 无效");
        }
        if (!sites.insert(subject.source).second)
        {
            return Error(7, "BINDING_CONFLICT", "同一来源只能确认一个条目");
        }
    }
    return std::nullopt;
}

void storage::StoreSubject(Database& db, const std::string& game, const Subject& subject)
{
    auto find = db.Prepare("SELECT game_id,external_id FROM external_ids WHERE source=? "
                           "AND (game_id=? OR external_id=?)");
    find.Bind(1, subject.source);
    find.Bind(2, game);
    find.Bind(3, subject.external_id);
    if (!find.Step())
    {
        auto bind = db.Prepare("INSERT INTO external_ids(game_id,source,external_id) VALUES(?,?,?)");
        bind.Bind(1, game);
        bind.Bind(2, subject.source);
        bind.Bind(3, subject.external_id);
        bind.Step();
    }
    else if (find.Text(0) != game || find.Text(1) != subject.external_id)
    {
        throw Error(7, "BINDING_CONFLICT", "该作品或外部 ID 已有其他关联");
    }
    for (const auto& [field, value] : subject.fields)
    {
        // 缺失值可能来自服务端的临时降级，保留上次成功获取的内容。
        if (value.find_first_not_of(" \t\r\n") != std::string::npos)
        {
            StoreField(db, game, field, subject.source, value, false);
        }
    }
}

Result<Metadata> Library::ApplySubject(const std::string& id, const Subject& subject,
                                       std::int64_t expected_revision, bool confirmed) const
{
    return ApplySubjects(id, Subjects(1, subject), expected_revision, confirmed);
}

Result<Metadata> Library::ApplySubjects(const std::string& id, const Subjects& subjects,
                                        std::int64_t expected_revision, bool confirmed) const
{
    if (!confirmed || subjects.empty())
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请核对来源与条目后确认关联");
    }
    if (const auto error = ValidateSubjects(subjects))
    {
        return *error;
    }
    return Modify(file_, id, expected_revision,
                  [&](Database& db, const std::string& game)
                  {
                      for (const auto& subject : subjects)
                      {
                          StoreSubject(db, game, subject);
                      }
                  });
}

Result<Metadata> Library::EditField(const std::string& id, const std::string& field,
                                    const std::optional<std::string>& value,
                                    std::int64_t expected_revision) const
{
    return Modify(file_, id, expected_revision,
                  [&](Database& db, const std::string& game)
                  {
                      if (value)
                      {
                          StoreField(db, game, field, "manual", *value, true);
                          return;
                      }
                      auto unlock = db.Prepare(
                          "UPDATE metadata_fields SET locked=0 WHERE game_id=? AND field=? AND locked=1");
                      unlock.Bind(1, game);
                      unlock.Bind(2, field);
                      unlock.Step();
                  });
}
} // namespace atri
