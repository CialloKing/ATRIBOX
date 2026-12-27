#pragma once

#include "core/export.hpp"

#include "application/metadata.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace atri
{
struct Installation
{
    std::string id;
    std::string device_id;
    std::string executable;
    std::string steam_app_id;
};

struct Edition
{
    std::string id;
    std::string name;
    std::vector<Installation> installations;
};

struct Game
{
    std::string id;
    std::string title;
    std::string status;
    std::int64_t revision = 0;
    std::string created_at;
    std::string updated_at;
    std::vector<Edition> editions;
    std::string display_title;
    std::string subtitle;
    std::string last_played;
    std::int64_t play_seconds = 0;
    int release_day = 0;
    std::string developer;
    std::string rating;
};

struct TagFilter
{
    std::vector<std::string> tags;
    std::string mode = "all";
    bool operator==(const TagFilter&) const = default;
};

struct LibraryFilter
{
    std::string installed;
    std::string source;
    std::optional<int> rating_min, rating_max;
    std::optional<std::int64_t> seconds_min, seconds_max;
    std::string released_from, released_to;
    TagFilter personal, site;
    bool operator==(const LibraryFilter&) const = default;
};

struct LibraryView
{
    std::string sort = "title";
    std::string game = "";
    std::string developer = "";
    LibraryFilter filter = LibraryFilter();
    bool include_activity = false;
    bool exact_title = false;
    bool include_details = false;
    bool group_play_status = false;
};

struct GameChanges
{
    std::optional<std::string> title;
    std::optional<std::string> status;
    std::optional<std::int64_t> expected_revision;
};

struct GameUpdate
{
    Game current;
    std::string title;
    std::string status;
};

struct UnlinkResult
{
    Game game;
    std::string edition_id;
    std::int64_t presets;
    std::int64_t tracked_programs;
    std::int64_t rule_revision;
};

using Games = std::vector<Game>;
using DeveloperGroups = std::map<std::string, std::set<std::string>>;

class Library
{
  public:
    ATRIBOX_API static bool SupportsSort(std::string_view sort);
    ATRIBOX_API static bool ValidStatus(std::string_view status);
    ATRIBOX_API explicit Library(std::filesystem::path file);
    ATRIBOX_API const std::filesystem::path& File() const;
    ATRIBOX_API Result<Game> Add(std::string title, std::string edition = "默认版",
                                 const std::filesystem::path& executable = "",
                                 const std::string& steamAppId = "",
                                 const std::optional<Subject>& confirmedSubject = std::nullopt) const;
    ATRIBOX_API Result<Game> Add(std::string title, std::string edition,
                                 const std::filesystem::path& executable, const std::string& steamAppId,
                                 const Subjects& confirmedSubjects) const;
    ATRIBOX_API Result<Game> Install(const std::string& id, const std::string& edition,
                                     const std::filesystem::path& executable,
                                     std::optional<std::int64_t> expected_revision,
                                     const std::string& steamAppId = "",
                                     const Subjects& confirmedSubjects = Subjects()) const;
    ATRIBOX_API Result<Game> Relocate(const std::string& id, const std::string& installationId,
                                      const std::filesystem::path& executable, std::int64_t expected_revision,
                                      bool preview, bool confirmed) const;
    ATRIBOX_API Result<UnlinkResult> Unlink(const std::string& id, const std::string& installationId,
                                            std::int64_t expected_revision, bool preview,
                                            bool confirmed) const;
    ATRIBOX_API Result<Games> List(const std::string& query = "", const std::string& status = "",
                                   const std::string& primary = "", const std::string& secondary = "",
                                   const LibraryView& view = LibraryView()) const;
    ATRIBOX_API Result<DeveloperGroups> Developers(const std::string& game = "") const;
    ATRIBOX_API Result<std::string> ActivityStamp() const;
    ATRIBOX_API Result<Game> Show(const std::string& id,
                                  std::optional<std::int64_t> expected_revision = std::nullopt) const;
    ATRIBOX_API Result<GameUpdate> PreviewUpdate(const std::string& id, const GameChanges& changes) const;
    ATRIBOX_API Result<Game> Update(const std::string& id, const GameChanges& changes) const;
    ATRIBOX_API Result<Game> Remove(const std::string& id, std::optional<std::int64_t> expected_revision,
                                    bool preview, bool confirmed) const;
    ATRIBOX_API Result<Metadata> GetMetadata(const std::string& id) const;
    ATRIBOX_API Result<Metadata> ApplySubject(const std::string& id, const Subject& subject,
                                              std::int64_t expected_revision, bool confirmed) const;
    ATRIBOX_API Result<Metadata> ApplySubjects(const std::string& id, const Subjects& subjects,
                                               std::int64_t expected_revision, bool confirmed) const;
    ATRIBOX_API Result<Metadata> EditField(const std::string& id, const std::string& field,
                                           const std::optional<std::string>& value,
                                           std::int64_t expected_revision) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
