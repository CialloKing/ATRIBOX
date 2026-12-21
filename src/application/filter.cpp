#include "application/sources.hpp"
#include "application/store.hpp"

#include <algorithm>
#include <sstream>

namespace atri::storage
{
namespace
{
bool ValidTags(const TagFilter& filter)
{
    return (filter.mode == "all" || filter.mode == "any" || filter.mode == "exclude") &&
           std::ranges::none_of(filter.tags,
                                [](const auto& tag)
                                {
                                    return tag.find_first_not_of(" \t\r\n") == tag.npos;
                                });
}

bool Matches(const TagFilter& filter, const std::set<std::string>& values)
{
    const auto has = [&](const auto& tag)
    {
        return values.contains(RequireText(tag));
    };
    if (filter.mode == "all")
    {
        return std::ranges::all_of(filter.tags, has);
    }
    return std::ranges::any_of(filter.tags, has) == (filter.mode == "any");
}

int Boundary(const std::string& value, bool upper)
{
    const auto date = ReleaseDay(value);
    if (!value.empty() && (!date || value.find_first_not_of("0123456789-") != value.npos ||
                           (value.size() != 4 && value.size() != 7 && value.size() != 10) ||
                           (value.size() >= 7 && value[4] != '-') || (value.size() == 10 && value[7] != '-')))
    {
        throw Error(2, "INVALID_FILTER", "发售日期请填写 YYYY、YYYY-MM 或 YYYY-MM-DD");
    }
    // 年或月作为上界时包含整个期间。未知日期仍由查询显式排除。
    if (upper && date && date % 100 == 0)
    {
        return date + (date % 10000 == 0 ? 1231 : 31);
    }
    return date;
}
} // namespace

void CheckFilter(const LibraryFilter& f)
{
    if (f == LibraryFilter())
    {
        return;
    }
    const auto from = Boundary(f.released_from, false);
    const auto to = Boundary(f.released_to, true);
    if ((!f.installed.empty() && f.installed != "yes" && f.installed != "no") ||
        (!f.source.empty() && std::ranges::none_of(MetadataSources(),
                                                   [&](const auto& site)
                                                   {
                                                       return f.source == site.key;
                                                   })) ||
        f.rating_min.value_or(1) < 1 || f.rating_max.value_or(10) > 10 ||
        f.rating_min.value_or(1) > f.rating_max.value_or(10) || f.seconds_min.value_or(0) < 0 ||
        (f.seconds_max && f.seconds_min.value_or(0) > *f.seconds_max) || (to && from > to) ||
        !ValidTags(f.personal) || !ValidTags(f.site))
    {
        throw Error(2, "INVALID_FILTER", "请检查安装状态、来源、评分、时长、日期范围和标签条件");
    }
}

void FilterGames(Database& db, Games& games, const LibraryFilter& f)
{
    if (games.empty() || f == LibraryFilter())
    {
        return;
    }
    const auto from = Boundary(f.released_from, false);
    const auto to = Boundary(f.released_to, true);
    // 仅查询通过权限与作品范围检查的 ID。多个版本、站点或标签不会展开成额外的结果行。
    auto details = db.Prepare(R"sql(
        SELECT (SELECT rating FROM reviews WHERE game_id=?1),
               EXISTS(SELECT 1 FROM external_ids WHERE game_id=?1 AND source=?2)
    )sql");
    details.Bind(2, f.source);
    auto tags = db.Prepare(R"sql(
        SELECT tag FROM personal_tags WHERE game_id=?1 AND ?2=1
        UNION ALL SELECT value FROM metadata_fields WHERE game_id=?1 AND ?2=0 AND field='tags' AND source<>'manual'
    )sql");
    std::erase_if(games,
                  [&](const Game& game)
                  {
                      if ((from || to) &&
                          (!game.release_day || game.release_day < from || (to && game.release_day > to)))
                      {
                          return true;
                      }
                      if (game.play_seconds < f.seconds_min.value_or(0) ||
                          (f.seconds_max && game.play_seconds > *f.seconds_max))
                      {
                          return true;
                      }
                      if (!f.installed.empty())
                      {
                          const bool installed =
                              std::ranges::any_of(game.editions,
                                                  [](const Edition& version)
                                                  {
                                                      return !version.installations.empty();
                                                  });
                          if (installed != (f.installed == "yes"))
                          {
                              return true;
                          }
                      }
                      if (f.rating_min || f.rating_max || !f.source.empty())
                      {
                          details.Bind(1, game.id);
                          details.Step();
                          const auto rating = details.Number(0);
                          const bool linked = details.Number(1) != 0;
                          details.Reset();
                          if ((!f.source.empty() && !linked) ||
                              ((f.rating_min || f.rating_max) &&
                               (rating < f.rating_min.value_or(1) || rating > f.rating_max.value_or(10))))
                          {
                              return true;
                          }
                      }
                      const auto match = [&](const TagFilter& filter, bool personal)
                      {
                          if (filter.tags.empty())
                          {
                              return true;
                          }
                          tags.Bind(1, game.id);
                          tags.Bind(2, personal);
                          std::set<std::string> values;
                          while (tags.Step())
                          {
                              if (personal)
                              {
                                  values.insert(tags.Text(0));
                                  continue;
                              }
                              std::istringstream lines(tags.Text(0));
                              for (std::string line; std::getline(lines, line);)
                              {
                                  if (line.find_first_not_of(" \t\r") != line.npos)
                                  {
                                      values.insert(RequireText(line));
                                  }
                              }
                          }
                          tags.Reset();
                          return Matches(filter, values);
                      };
                      return !match(f.personal, true) || !match(f.site, false);
                  });
}
} // namespace atri::storage
