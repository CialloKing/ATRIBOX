#pragma once

#include <QImage>
#include <nlohmann/json.hpp>

class QIODevice;

QString ReportDuration(const nlohmann::json& seconds);
bool WriteReportImage(QIODevice& output, const nlohmann::json& report);
