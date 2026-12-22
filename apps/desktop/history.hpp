#pragma once

#include "ui.hpp"
#include <QDateTime>
#include <QStringList>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>

namespace history
{
inline QStringList Changes(const nlohmann::json& changes)
{
    QStringList lines;
    for (const auto& change : changes)
    {
        const auto& op = change.at("action");
        const QString type = op == "create"   ? Ui("新增", "Add", "追加")
                             : op == "remove" ? Ui("移除", "Remove", "削除")
                                              : Ui("替换", "Replace", "置換");
        lines << type + "    " + QString::fromStdString(change.at("path").get<std::string>());
    }
    if (changes.empty())
    {
        lines << Ui("内容一致，无需替换。", "Identical contents. No replacement needed.", "内容は同一です。");
    }
    return lines;
}

inline QString Duration(std::int64_t seconds)
{
    return QString("%1:%2:%3")
        .arg(seconds / 3600)
        .arg(seconds / 60 % 60, 2, 10, QChar('0'))
        .arg(seconds % 60, 2, 10, QChar('0'));
}

inline QString Time(const std::string& value)
{
    return QDateTime::fromString(QString::fromStdString(value), Qt::ISODateWithMs)
        .toLocalTime()
        .toString("yyyy-MM-dd hh:mm:ss");
}
} // namespace history
