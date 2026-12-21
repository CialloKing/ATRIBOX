#pragma once

#include <QIcon>
#include <QPixmap>
#include <string>

QIcon BrandIcon();
void PaintCover(QPainter& painter, const QRect& rect, const QPixmap& image);
QPixmap Cover(const QString& directory, const QString& id);
QImage DecodeCover(const std::string& bytes);
bool SaveCover(const QString& directory, const QString& id, const QImage& image);
bool SaveCover(const QString& directory, const QString& id, const QString& source);
