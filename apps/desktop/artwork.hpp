#pragma once

#include <QIcon>
#include <QPixmap>

QIcon BrandIcon();
void PaintCover(QPainter& painter, const QRect& rect, const QPixmap& image);
QPixmap Cover(const QString& directory, const QString& id);
bool SaveCover(const QString& directory, const QString& id, const QString& source);
