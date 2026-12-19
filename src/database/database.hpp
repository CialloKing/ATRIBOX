#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

#include <sqlite3.h>

namespace atri
{
inline constexpr int schema_version = 2;

std::string NewId();

enum class Access
{
    Read,
    Write,
    Create
};

class Statement
{
  public:
    Statement(sqlite3* db, const char* sql);
    void Bind(int index, const std::string& value);
    void Bind(int index, std::int64_t value);
    bool Step();
    std::string Text(int column) const;
    std::int64_t Number(int column) const;

  private:
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> stmt_;
};

class Database
{
    friend class Transaction;

  public:
    Database(const std::filesystem::path& file, Access access);
    Statement Prepare(const char* sql);
    void Execute(const char* sql);
    std::int64_t Version();
    void Verify();
    void Backup(const std::filesystem::path& destination);

  private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close_v2)> db_;
    std::int64_t Scalar(const char* sql);
    void CheckIdentity();
    void Upgrade(const std::filesystem::path& file);
};

class Transaction
{
  public:
    explicit Transaction(Database& database);
    ~Transaction();
    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    void Commit();

  private:
    Database& database_;
    bool pending_ = true;
};
} // namespace atri
