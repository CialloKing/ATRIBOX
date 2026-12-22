#pragma once

#include <QImage>
#include <nlohmann/json.hpp>

class QIODevice;

QString ReportDuration(const nlohmann::json& seconds);
QColor ReportDayColor(qint64 seconds);
QImage ReportPreview(const nlohmann::json& report);
bool WriteReportImage(QIODevice& output, const nlohmann::json& report);
