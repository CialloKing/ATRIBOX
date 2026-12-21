#include "application/store.hpp"

#include <algorithm>
#include <charconv>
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
        "cover",   "background", "tags",    "characters", "cast",        "related",   "rating"
    };
    // clang-format on
    return names;
}

bool ValidExternalId(const std::string& source, const std::string& id)
{
    std::string_view number(id);
    if (source == "vndb" && number.starts_with("v"))
    {
        number.remove_prefix(1);
    }
    else if (source != "bangumi" && source != "steam")
    {
        return false;
    }
    if (number.empty() || number.front() == '0')
    {
        return false;
    }
    std::uint32_t value;
    const auto end = number.data() + number.size();
    const auto result = std::from_chars(number.data(), end, value);
    return result.ec == std::errc() && result.ptr == end;
}

namespace
{
int Priority(const std::string& field, const std::string& source)
{
    if (source == "manual")
    {
        return 0;
    }
    if (field == "english" || field == "developer" || field == "edition")
    {
        return source == "vndb" ? 3 : source == "steam" ? 2 : 1;
    }
    if (field == "background" && source == "steam")
    {
        return 4;
    }
    return source == "bangumi" ? 3 : source == "vndb" ? 2 : 1;
}

} // namespace

Metadata storage::ReadMetadata(Database& db, const Game& game)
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
    auto rows = db.Prepare("SELECT field,source,value,locked FROM metadata_fields WHERE game_id=?");
    rows.Bind(1, game.id);
    std::set<std::string> tags;
    while (rows.Step())
    {
        const auto field = rows.Text(0);
        const auto source = rows.Text(1);
        const auto value = rows.Text(2);
        result.alternatives[field][source] = value;
        // 站点评分的量表不同，不能取最大值或合成个人评分。
        if (field == "rating" && source != "manual")
        {
            continue;
        }
        if (field == "tags" && source != "manual")
        {
            std::istringstream lines(value);
            for (std::string line; std::getline(lines, line);)
            {
                if (!line.empty())
                {
                    tags.insert(line);
                }
            }
        }
        auto& current = result.fields[field];
        if (rows.Number(3) || current.source.empty() ||
            (!current.locked && Priority(field, source) > Priority(field, current.source)))
        {
            current = MetadataValue(value, source, rows.Number(3) != 0);
        }
    }
    if (!tags.empty() && !result.fields.at("tags").locked)
    {
        auto& merged = result.fields.at("tags");
        merged = MetadataValue("", "merged");
        for (const auto& tag : tags)
        {
            merged.value += (merged.value.empty() ? "" : "\n") + tag;
        }
    }
    return result;
}

namespace
{
void StoreField(Database& db, const std::string& game, const std::string& field, const std::string& source,
                const std::string& value)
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
    save.Bind(5, source == "manual");
    save.Step();
}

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
                      auto result = ReadMetadata(db, game);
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
                      auto result = ReadMetadata(db, Find(db, id));
                      transaction.Commit();
                      return result;
                  });
}

Result<Metadata> Library::ApplySubject(const std::string& id, const Subject& subject,
                                       std::int64_t expected_revision, bool confirmed) const
{
    if (!confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请核对来源与条目后确认关联");
    }
    if (!ValidExternalId(subject.source, subject.external_id))
    {
        return Error(2, "INVALID_EXTERNAL_ID", "资料来源或外部 ID 无效");
    }
    return Modify(file_, id, expected_revision,
                  [&](Database& db, const std::string& game)
                  {
                      auto find = db.Prepare("SELECT game_id,external_id FROM external_ids WHERE source=? "
                                             "AND (game_id=? OR external_id=?)");
                      find.Bind(1, subject.source);
                      find.Bind(2, game);
                      find.Bind(3, subject.external_id);
                      if (!find.Step())
                      {
                          auto bind = db.Prepare(
                              "INSERT INTO external_ids(game_id,source,external_id) VALUES(?,?,?)");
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
                              StoreField(db, game, field, subject.source, value);
                          }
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
                          StoreField(db, game, field, "manual", *value);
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
