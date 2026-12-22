#pragma once

#include "core/export.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <sqlite3.h>

namespace atri
{
ATRIBOX_API int DatabaseSchemaId();
ATRIBOX_API std::string NewId();

enum class Access
{
    Read,
    Write,
    Create
};

class Statement
{
  public:
    ATRIBOX_API Statement(sqlite3* db, const char* sql);
    ATRIBOX_API void Bind(int index, const std::string& value);
    ATRIBOX_API void Bind(int index, std::int64_t value);
    ATRIBOX_API bool Step();
    ATRIBOX_API void Reset();
    ATRIBOX_API std::string Text(int column) const;
    ATRIBOX_API std::int64_t Number(int column) const;

  private:
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt_;
};

class Database
{
    friend class Transaction;

  public:
    ATRIBOX_API Database(const std::filesystem::path& file, Access access);
    ATRIBOX_API std::filesystem::path File() const;
    ATRIBOX_API Statement Prepare(const char* sql);
    ATRIBOX_API void Execute(const char* sql);
    ATRIBOX_API std::int64_t Changes() const;
    ATRIBOX_API void BackupTo(const std::filesystem::path& destination);
    ATRIBOX_API void Verify(bool full);

  private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db_;
    bool CheckIdentity();
};

class Transaction
{
  public:
    ATRIBOX_API explicit Transaction(Database& database, Access mode = Access::Write);
    ATRIBOX_API ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    ATRIBOX_API void Commit();

  private:
    Database& database_;
    bool pending_ = true;
};
} // namespace atri
