#pragma once

#include <QColor>
#include <QPalette>
#include <optional>

struct CustomTheme
{
    bool dark = false;
    QColor accent = QColor("#368ceb");

    static CustomTheme Dark();
    static std::optional<CustomTheme> Decode(const QByteArray& data);
    QByteArray Encode() const;
    QPalette Palette() const;
};

QColor ReadableColor(const QColor& original, const QColor& background);
void ApplyWidgetTheme(const CustomTheme& theme, bool animations, const QString& pageStyle = {});
