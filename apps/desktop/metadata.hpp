#pragma once

#include "application/batch_metadata.hpp"
#include <QString>
#include <optional>

class QWidget;

// 关联作品只允许浏览，返回用户选择打开的库内作品 ID。
std::string ReviewMetadata(QWidget* parent, const atri::Library& library, atri::Metadata info,
                           const QString& initialQuery, const atri::MetadataRequests& sources,
                           const std::optional<QString>& relatedSource = std::nullopt);
