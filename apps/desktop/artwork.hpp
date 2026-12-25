#pragma once

#include <QIcon>
#include <QPixmap>
#include <QVariantMap>
#include <string>

namespace atri
{
struct Game;
}

inline constexpr QSize ThumbnailSize(300, 400);

class QSettings;
QPixmap GameBackdrop(const QString& directory, const QString& id, const QSettings& settings);
bool BlurCover(const QSettings& settings, const QString& id);
QIcon BrandIcon();
qreal CoverOpacity(const atri::Game& game);
QPixmap ScaledCover(const QString& directory, const atri::Game& game, const QSize& bounds);
void PaintCover(QPainter& painter, const QRect& rect, const QPixmap& image, qreal opacity, bool fill = false);
QString CoverPath(const QString& directory, const QString& id);
unsigned CoverGeneration();
void ClearArtworkCache();
void InvalidateCover(const QString& path);
QImage ReadCover(const QString& path);
QImage CropCover(const QImage& image, const QVariantMap& crop);
QString CoverKey(const QString& directory, const QString& id, bool thumbnail);
QImage CoverImage(const QString& directory, const QString& id, bool thumbnail);
QPixmap Cover(const QString& directory, const QString& id, bool thumbnail = false);
QImage DecodeCover(const std::string& bytes);
std::string CoverPng(const std::string& bytes);
bool SaveArtwork(const QString& path, const QImage& image);
bool SaveCover(const QString& directory, const QString& id, const QImage& image,
               const QVariantMap& crop = QVariantMap());
bool SaveCrop(const QString& directory, const QString& id, const QVariantMap& crop);
