#include "application/collections.hpp"
#include "application/store.hpp"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

namespace atri
{
namespace
{
void RequireCollection(Database& db, const std::string& id, bool custom = false)
{
    if (custom && id == "favorites")
    {
        throw Error(2, "FIXED_COLLECTION", "收藏夹不能改名、删除或移动");
    }
    auto row = db.Prepare("SELECT 1 FROM collections WHERE id=?");
    row.Bind(1, id);
    if (!row.Step())
    {
        throw Error(3, "COLLECTION_NOT_FOUND", "找不到该分类，请刷新游戏库");
    }
}
} // namespace

bool Collection::Contains(const std::string& game) const
{
    return std::ranges::find(games, game) != games.end();
}

Games Collection::Select(Games visible, bool keepSearchOrder) const
{
    if (keepSearchOrder)
    {
        const std::unordered_set<std::string> members(games.begin(), games.end());
        std::erase_if(visible,
                      [&](const Game& game)
                      {
                          return !members.contains(game.id);
                      });
        return visible;
    }
    std::unordered_map<std::string, Game*> byId;
    for (auto& game : visible)
    {
        byId.emplace(game.id, &game);
    }
    Games selected;
    for (const auto& member : games)
    {
        if (auto match = byId.find(member); match != byId.end())
        {
            selected.push_back(std::move(*match->second));
        }
    }
    return selected;
}

Result<CollectionList> Collections::List(const std::string& game) const
{
    auto result =
        storage::Invoke(file_, Access::Read,
                        [&](Database& db)
                        {
                            // 隐藏或已移出的作品保留关系，但不返回 ID、位置或包含它们的计数。
                            auto rows = db.Prepare(R"sql(
            SELECT c.id,c.name,g.id FROM collections c
            LEFT JOIN collection_members m ON c.id=m.collection_id
            LEFT JOIN accessible_games g ON g.id=m.game_id AND g.deleted_at IS NULL
            WHERE ?1='' OR g.id=?1
            ORDER BY c.position,c.id,m.position,m.game_id
        )sql");
                            rows.Bind(1, game);
                            CollectionList list;
                            while (rows.Step())
                            {
                                if (list.empty() || list.back().id != rows.Text(0))
                                {
                                    list.emplace_back(rows.Text(0), rows.Text(1), std::vector<std::string>());
                                }
                                if (!rows.Text(2).empty())
                                {
                                    list.back().games.push_back(rows.Text(2));
                                }
                            }
                            return list;
                        });
    if (const auto* error = std::get_if<Error>(&result); error && error->code == "GAME_NOT_FOUND")
    {
        // 第一次打开空档案时也显示收藏夹，不为只读操作建库。
        CollectionList list;
        if (game.empty())
        {
            list.emplace_back("favorites", "", std::vector<std::string>());
        }
        return list;
    }
    return result;
}

Result<std::string> Collections::Save(const std::string& id, const std::string& name) const
{
    return storage::Invoke(
        file_, id.empty() ? Access::Create : Access::Write,
        [&](Database& db)
        {
            const auto title = storage::RequireText(name);
            Transaction tx(db);
            if (!id.empty())
            {
                RequireCollection(db, id, true);
            }
            auto duplicate = db.Prepare("SELECT 1 FROM collections WHERE name=? AND id<>?");
            duplicate.Bind(1, title);
            duplicate.Bind(2, id);
            if (duplicate.Step())
            {
                throw Error(7, "COLLECTION_EXISTS", "已存在同名分类");
            }
            const auto key = id.empty() ? NewId() : id;
            auto save = db.Prepare(
                id.empty() ? "INSERT INTO collections SELECT ?1,?2,max(position)+1 FROM collections"
                           : "UPDATE collections SET name=?2 WHERE id=?1");
            save.Bind(1, key);
            save.Bind(2, title);
            save.Step();
            tx.Commit();
            return key;
        });
}

Result<bool> Collections::Remove(const std::string& id) const
{
    return storage::Invoke(file_, Access::Write,
                           [&](Database& db)
                           {
                               Transaction tx(db);
                               RequireCollection(db, id, true);
                               auto remove = db.Prepare("DELETE FROM collections WHERE id=?");
                               remove.Bind(1, id);
                               remove.Step();
                               tx.Commit();
                               return true;
                           });
}

void storage::WriteMember(Database& db, const std::string& id, const std::string& game, bool member)
{
    auto save = db.Prepare(member ? "INSERT INTO collection_members SELECT ?1,?2,coalesce(max(position),0)+1 "
                                    "FROM collection_members WHERE collection_id=?1 ON CONFLICT DO NOTHING"
                                  : "DELETE FROM collection_members WHERE collection_id=?1 AND game_id=?2");
    save.Bind(1, id);
    save.Bind(2, game);
    save.Step();
}

Result<bool> Collections::SetMember(const std::string& id, const std::string& game, bool member,
                                    std::optional<std::int64_t> revision) const
{
    return storage::Invoke(file_, Access::Write,
                           [&](Database& db)
                           {
                               Transaction tx(db);
                               RequireCollection(db, id);
                               const auto current = storage::Find(db, game, revision);
                               storage::WriteMember(db, id, current.id, member);
                               tx.Commit();
                               return member;
                           });
}

Result<bool> Collections::Move(const std::string& id, const std::string& game,
                               const std::string& before) const
{
    return storage::Invoke(
        file_, Access::Write,
        [&](Database& db)
        {
            Transaction tx(db);
            const bool member = !game.empty();
            RequireCollection(db, id, !member);
            const auto& source = member ? game : id;
            const auto position = [&](const std::string& target)
            {
                if (member)
                {
                    storage::Find(db, target);
                }
                else
                {
                    RequireCollection(db, target, true);
                }
                auto row = db.Prepare(
                    member ? "SELECT position FROM collection_members WHERE game_id=?1 AND collection_id=?2"
                           : "SELECT position FROM collections WHERE id=?1");
                row.Bind(1, target);
                if (member)
                {
                    row.Bind(2, id);
                }
                if (!row.Step())
                {
                    throw Error(3, "MEMBER_NOT_FOUND", "作品不在此分类中");
                }
                return row.Number(0);
            };
            position(source);
            // 以目标 ID 定位，不能用经过隐私过滤的行号重写整个成员表。
            std::int64_t slot = 0;
            if (!before.empty())
            {
                slot = position(before);
                auto shift =
                    db.Prepare(member ? "UPDATE collection_members SET position=position+1 WHERE "
                                        "position>=?1 AND collection_id=?2"
                                      : "UPDATE collections SET position=position+1 WHERE position>=?1");
                shift.Bind(1, slot);
                if (member)
                {
                    shift.Bind(2, id);
                }
                shift.Step();
            }
            else
            {
                auto end = db.Prepare(
                    member ? "SELECT max(position)+1 FROM collection_members WHERE collection_id=?1"
                           : "SELECT max(position)+1 FROM collections");
                if (member)
                {
                    end.Bind(1, id);
                }
                end.Step();
                slot = end.Number(0);
            }
            auto move = db.Prepare(
                member ? "UPDATE collection_members SET position=?1 WHERE game_id=?2 AND collection_id=?3"
                       : "UPDATE collections SET position=?1 WHERE id=?2");
            move.Bind(1, slot);
            move.Bind(2, source);
            if (member)
            {
                move.Bind(3, id);
            }
            move.Step();
            tx.Commit();
            return true;
        });
}
} // namespace atri
