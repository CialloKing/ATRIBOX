#pragma once

#include <QDateTime>
#include <cstdint>
#include <string>

namespace history
{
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
