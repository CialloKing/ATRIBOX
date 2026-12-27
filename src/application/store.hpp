#pragma once

#include "application/library.hpp"
#include "database/database.hpp"

#include <type_traits>

namespace atri::storage
{
// 仅计时与自动备份线程需要持续访问隐藏作品。权限不传给新线程或其他档案。
class LocalProcessing
{
  public:
    explicit LocalProcessing(const std::filesystem::path& file);
    ~LocalProcessing();
    LocalProcessing(const LocalProcessing&) = delete;
    LocalProcessing& operator=(const LocalProcessing&) = delete;

  private:
    std::filesystem::path previous_;
};

bool ContainsPrivateData(Database& db, const std::string& document);
void CheckLocalDatabase(const std::filesystem::path& file);
Database OpenLibrary(const std::filesystem::path& file, Access access);

template <typename Operation>
auto Invoke(const std::filesystem::path& file, Access access, Operation operation)
    -> Result<std::invoke_result_t<Operation, Database&>>
{
    try
    {
        CheckLocalDatabase(file);
        // 预览和查询空档案不应创建任何文件。只有首次登记才拥有建库权限。
        if (access != Access::Create && !std::filesystem::exists(file))
        {
            if constexpr (std::is_same_v<std::invoke_result_t<Operation, Database&>, Games>)
            {
                return Games();
            }
            return Error(3, "GAME_NOT_FOUND", "找不到该作品");
        }
        auto db = OpenLibrary(file, access);
        return operation(db);
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const std::filesystem::filesystem_error&)
    {
        return Error(9, "FILE_ACCESS_FAILED", "无法访问文件或目录");
    }
}

std::string RequireTag(const std::string& value);
void WriteMember(Database& db, const std::string& id, const std::string& game, bool member);
void WriteGame(Database& db, const std::string& id, const std::string& title, const std::string& status);
void MarkPlaying(Database& db, const std::string& edition);
Statement SteamTimes(Database& db, const std::string& game);
std::string RequireText(const std::string& value);
std::string PathKey(const std::filesystem::path& path);
Game Find(Database& db, const std::string& id, std::optional<std::int64_t> expected = std::nullopt);
int ReleaseDay(std::string_view date);
std::u32string TitleKey(std::string_view text);
void CheckFilter(const LibraryFilter& filter);
void FilterGames(Database& db, Games& games, const LibraryFilter& filter);
void SearchGames(Database& db, Games& games, const std::string& query, bool exactTitle);
DeveloperGroups ReadDevelopers(Database& db, const std::string& game);
void ReadDisplayFields(Database& db, Games& games, const std::string& primary, const std::string& secondary,
                       bool release, bool details);
Metadata ReadMetadata(Database& db, const Game& game, const SourceOrder& order);
std::optional<Error> ValidateSubjects(const Subjects& subjects);
void StoreSubject(Database& db, const std::string& game, const Subject& subject);
void StoreField(Database& db, const std::string& game, const std::string& field, const std::string& source,
                const std::string& value, bool locked);
void Touch(Database& db, const std::string& id);
void QueueChange(Database& db, const std::string& edition, const std::string& domain,
                 const std::string& record, bool gameExit = false);
void Detach(Database& db, const std::string& game, const std::string& edition,
            const std::string& installation);
} // namespace atri::storage
