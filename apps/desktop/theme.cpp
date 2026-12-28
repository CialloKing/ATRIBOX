#include "theme.hpp"

#include <QApplication>
#include <QPixmapCache>
#include <QResource>
#include <QSettings>
#include <QStyleHints>

void ApplyTheme(const QSettings& settings)
{
    const bool performance = settings.value("performance", false).toBool();
    const bool animations = !performance && settings.value("animation", true).toBool();
    const auto mode = settings.value("theme", 0).toInt();
    auto* hints = qApp->styleHints();
    CustomTheme theme;
    if (mode == 2)
    {
        hints->unsetColorScheme();
    }
    if (mode == 3)
    {
        theme = CustomTheme::Decode(settings.value("customTheme").toByteArray()).value_or(CustomTheme());
    }
    else if (mode == 1 || (mode == 2 && hints->colorScheme() == Qt::ColorScheme::Dark))
    {
        theme = CustomTheme(true, QColor("#69b5ff"));
    }
    if (mode != 2)
    {
        hints->setColorScheme(theme.dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    }
    ApplyWidgetTheme(theme, animations, QString::fromUtf8(QResource(":/desktop.qss").uncompressedData()));
    QPixmapCache::setCacheLimit((performance ? 12 : 48) * 1024);
}
