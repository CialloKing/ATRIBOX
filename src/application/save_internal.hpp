#pragma once

#include "application/saves.hpp"
#include "application/store.hpp"
#include "core/content.hpp"
#include "core/path.hpp"

namespace atri::save
{
namespace fs = std::filesystem;
using Json = Saves::Json;

struct Root
{
    std::string id;
    std::string kind;
    fs::path location;
    std::vector<std::string> exclude;
};

struct Scope
{
    std::string game;
    std::string edition;
    std::string installation;
    std::string steam;
    fs::path executable;
    std::int64_t gameRevision = 0;
    std::int64_t revision = 0;
    Json definition;
    std::vector<Root> roots;
};

Scope Load(Database& db, const fs::path& file, const std::string& installation, bool required = true);
Json Describe(const Scope& scope);

template <class Operation> Result<Json> Apply(const fs::path& file, Access access, Operation operation)
{
    try
    {
        return storage::Invoke(file, access, operation);
    }
    catch (const Json::exception&)
    {
        return Error(11, "INVALID_DOCUMENT", "存档规则或清单格式无效，请检查版本和字段类型");
    }
}
} // namespace atri::save
