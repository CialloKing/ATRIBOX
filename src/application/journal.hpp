#pragma once
#include "application/library.hpp"
#include <nlohmann/json.hpp>

namespace atri
{
struct Review
{
    int rating = 0;
    std::vector<std::string> tags;
    std::string note;
};

struct Route
{
    std::string id;
    std::string name;
    std::string status = "unplayed";
    std::string date;
    int rating = 0;
    std::string note;
    std::string snapshot;
    bool spoiler = false;
};

class Journal
{
  public:
    using Json = nlohmann::json;
    explicit Journal(std::filesystem::path file) : file_(std::move(file))
    {
    }
    Result<Json> Personal(const std::string& game) const;
    Result<Json> SetPersonal(const std::string& game, std::int64_t revision, const Review& review) const;
    Result<Json> Routes(const std::string& game, bool reveal = false) const;
    Result<Json> Edit(const std::string& game, std::int64_t revision, const Route& route, bool remove,
                      bool confirmed) const;
    Result<Json> Gallery(const std::string& game, bool reveal = false) const;
    Result<Json> Capture(const std::string& game, std::string_view png, bool spoiler) const;
    Result<Json> Mark(const std::string& game, std::int64_t revision, const std::string& id, bool spoiler,
                      bool background) const;
    std::filesystem::path Picture(const std::string& id) const;

  private:
    std::filesystem::path file_;
};
} // namespace atri
