#pragma once

#include <QColor>
#include <QPalette>
#include <optional>

class QImage;
class QSettings;
class QWidget;

struct CustomTheme
{
    bool dark = false;
    QColor accent = QColor("#368ceb");

    static std::optional<CustomTheme> Decode(const QByteArray& data);
    QByteArray Encode() const;
    QPalette Palette() const;
};

bool EditTheme(QWidget& parent, CustomTheme& theme, const QImage& cover);
QColor ReadableColor(const QColor& original, const QColor& background);
void ApplyTheme(QWidget& window, const QSettings& settings);
