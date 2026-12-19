#pragma once

#include <QIcon>
#include <QPixmap>

QIcon BrandIcon();
QPixmap Cover(const QString& directory, const QString& id);
bool SaveCover(const QString& directory, const QString& id, const QString& source);
