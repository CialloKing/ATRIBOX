#pragma once

#include <QIcon>

class QWidget;
enum class Glyph
{
    Back,
    Up,
    Down,
    Chevron,
    Search,
    Info,
    More,
    Plus,
    Play,
    Star,
    Saved
};
QIcon Symbol(Glyph glyph, bool primary = false);
void Notify(QWidget& window, const QString& message);
