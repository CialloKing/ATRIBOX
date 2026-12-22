#pragma once

#include "sync/transfer.hpp"

namespace atri::sync
{
using FieldHeads = std::map<std::string, Names>;
struct LibraryPlan
{
    FieldHeads heads;
    Records upload;
    Records download;
    Records conflicts;
};

// 事件的父项始终来自同一作品的同一字段。版本关系不依赖设备时钟或批次枚举顺序。
class FieldHistory
{
  public:
    void Add(const std::string& field, const Json& event);
    void Merge(LibraryPlan& plan, const std::string& field, const Json& local, const std::string& choice,
               bool upload, bool download) const;

  private:
    Records values_;
    Names parents_;
};

using LibraryHistory = std::map<std::string, FieldHistory>;
} // namespace atri::sync
