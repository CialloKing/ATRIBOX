#pragma once

#include <QIcon>
#include <QPixmap>
#include <QVariantMap>
#include <string>

inline constexpr QSize ThumbnailSize(300, 400);

QIcon BrandIcon();
void PaintCover(QPainter& painter, const QRect& rect, const QPixmap& image, bool fill = false);
QString CoverPath(const QString& directory, const QString& id);
void InvalidateCover(const QString& path);
QImage ReadCover(const QString& path);
QImage CropCover(const QImage& image, const QVariantMap& crop);
QPixmap Cover(const QString& directory, const QString& id, bool thumbnail = false);
QImage DecodeCover(const std::string& bytes);
std::string CoverPng(const std::string& bytes);
bool SaveArtwork(const QString& path, const QImage& image);
bool SaveCover(const QString& directory, const QString& id, const QImage& image,
               const QVariantMap& crop = QVariantMap());
bool SaveCrop(const QString& directory, const QString& id, const QVariantMap& crop);
