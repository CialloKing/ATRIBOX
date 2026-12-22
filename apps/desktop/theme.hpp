#pragma once

#include <QColor>

class QSettings;
class QWidget;

QColor ReadableColor(const QColor& original, const QColor& background);
void ApplyTheme(QWidget& window, const QSettings& settings);
