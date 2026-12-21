#include "application/batch_edit.hpp"
#include "application/store.hpp"

#include <unordered_set>

namespace atri
{
namespace
{
using Field = BatchChange::Field;

void EditOne(Database& db, const Game& game, const BatchChange& change, EditRow& row, bool preview)
{
    if (change.field == Field::Status)
    {
        row.before = game.status;
        row.after = change.value;
        if (!preview && row.before != row.after)
        {
            storage::WriteGame(db, game.id, game.title, change.value);
        }
        return;
    }

    const bool tag = change.field == Field::Tag;
    auto query = db.Prepare(
        tag ? "SELECT EXISTS(SELECT 1 FROM personal_tags WHERE game_id=?1 AND tag=?2)"
            : "SELECT EXISTS(SELECT 1 FROM collection_members WHERE game_id=?1 AND collection_id=?2) "
              "FROM collections WHERE id=?2");
    query.Bind(1, game.id);
    query.Bind(2, change.value);
    if (!query.Step())
    {
        throw Error(3, "COLLECTION_NOT_FOUND", "找不到该分类，请刷新游戏库");
    }
    row.before = query.Number(0) ? "present" : "absent";
    row.after = change.add ? "present" : "absent";
    if (preview || row.before == row.after)
    {
        return;
    }
    if (tag)
    {
        // 只写目标标签，保留评分、笔记和其余标签。
        auto save = db.Prepare(change.add ? "INSERT INTO personal_tags VALUES(?,?)"
                                          : "DELETE FROM personal_tags WHERE game_id=? AND tag=?");
        save.Bind(1, game.id);
        save.Bind(2, change.value);
        save.Step();
        storage::Touch(db, game.id);
    }
    else
    {
        storage::WriteMember(db, change.value, game.id, change.add);
    }
}
} // namespace

Result<EditRows> EditSelection(const Library& library, const std::vector<EditTarget>& targets,
                               const BatchChange& change, bool preview)
{
    const auto mode = preview ? Access::Read : Access::Write;
    return storage::Invoke(library.File(), mode,
                           [&](Database& db)
                           {
                               auto edit = change;
                               if (edit.field == Field::Tag)
                               {
                                   edit.value = storage::RequireTag(edit.value);
                               }
                               else if (edit.field == Field::Status && !storage::ValidStatus(edit.value))
                               {
                                   throw Error(2, "INVALID_STATUS", "未知的游玩状态");
                               }

                               EditRows rows;
                               std::unordered_set<std::string> seen;
                               for (const auto& target : targets)
                               {
                                   if (!seen.insert(target.id).second)
                                   {
                                       continue;
                                   }
                                   EditRow row;
                                   row.target = target;
                                   try
                                   {
                                       // 每部作品的可见性、修订和写入处在同一事务。单项失败不回滚已提交项。
                                       Transaction tx(db, mode);
                                       const auto game = storage::Find(db, target.id);
                                       row.title = game.title;
                                       row.target.revision = game.revision;
                                       if (game.revision != target.revision)
                                       {
                                           throw Error(7, "REVISION_CONFLICT", "作品已变更，请重新预览");
                                       }
                                       EditOne(db, game, edit, row, preview);
                                       tx.Commit();
                                   }
                                   catch (const Error& error)
                                   {
                                       // 隐藏或已移出的作品不进入预览、计数、失败列表及重试集。
                                       if (error.code == "GAME_NOT_FOUND")
                                       {
                                           continue;
                                       }
                                       row.error = error;
                                   }
                                   rows.push_back(std::move(row));
                               }
                               return rows;
                           });
}
} // namespace atri
