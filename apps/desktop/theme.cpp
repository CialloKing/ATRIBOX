#include "theme.hpp"

#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPixmapCache>
#include <QRegularExpression>
#include <QSettings>
#include <QStyle>
#include <QStyleHints>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cmath>

namespace
{
const auto libraryStyle = R"qss(
    QWidget { font-family: "Microsoft YaHei UI"; font-size: 14px; color: @text; }
    #window, QListWidget, QScrollArea { background: @window; border: none; }
    #header { background: @base; border-bottom: 1px solid @border; }
    #sidebar { background: @base; border-right: 1px solid @border; }
    #sidebar QListWidget { background: transparent; }
    /* Qt 默认按文字区域画焦点框。整行预留边框，切换焦点时文字和行高保持不变。 */
    #sidebar QListWidget:focus, #settingsCategories:focus { outline: none; }
    #sidebar QListWidget::item, #settingsCategories::item {
        padding: 8px 4px; border: 1px solid transparent; border-radius: 6px;
    }
    #sidebar QListWidget::item:focus, #settingsCategories::item:focus { border-color: @accent; }
    QPushButton[navigation="true"], #toggleCollections {
        text-align: left; border-color: transparent; background: transparent; min-height: 36px;
    }
    QPushButton[navigation="true"]:hover, QPushButton[navigation="true"]:checked,
    QPushButton[navigation="true"]:pressed, #toggleCollections:hover { background: @tint; }
    QPushButton[navigation="true"][keyboardFocus="true"]:focus { border: 2px solid @accent; min-height: 34px; }
    #toggleCollections:checked { background: transparent; border-color: transparent; }
    #cardTools QPushButton { min-height: 0; padding: 0; border-radius: 15px; font-weight: bold; }
    #cardTools QPushButton:hover, #cardTools #quickPlay { background: @accent; color: @onAccent; border-color: @accent; }
    #cardTools #quickPlay:hover { background: @hover; }
    #addGame { background: @accent; color: @onAccent; border: none; border-radius: 7px;
               padding: 0 26px 0 12px; min-height: 36px; font-weight: bold; }
    #addGame:hover { background: @hover; }
    #addGame:focus { outline: 2px solid @text; }
    #addGame::menu-button { width: 23px; border-left: 1px solid @tint; }
    QSplitter::handle { background: @border; }
    QSplitter::handle:hover { background: @accent; }
    #panel { background: @base; border-left: 1px solid @border; }
    #detailTabs::pane { border: none; background: @base; }
    #detailTabs QTabBar::tab { color: @muted; padding: 8px 14px; border-bottom: 2px solid @border; }
    #detailTabs QTabBar::tab:selected { color: @accent; border-color: @accent; font-weight: bold; }
    #detailTabs QListWidget { background: @base; }
    #detailTabs QListWidget::item { padding: 6px; }
    #launchOptions { padding: 0; background: @tint; }
    #settingsCategories { border-right: 1px solid @border; padding-right: 7px; }
    #settingsCategories::item { padding: 8px; }
    #settingsCategories::item:hover, #settingsCategories::item:selected { color: @accent; background: @tint; }
    #settingsTabs::pane { border: none; }
    #settingsTabs QTabBar::tab { color: @muted; padding: 8px 16px; border-bottom: 2px solid @border; }
    #settingsTabs QTabBar::tab:selected { color: @accent; border-color: @accent; font-weight: bold; }
    QFrame[accountPanel="true"] { background: @base; border: 1px solid @border; border-radius: 10px; }
    QLabel#accountTitle { font-size: 17px; font-weight: bold; }
    #settingsTabs QPushButton:disabled, #useMetadataCover:disabled { color: @muted; background: @window; }
    #notification { background: @accent; color: @onAccent; padding: 10px 20px; border-radius: 8px; }
    #brand { font: bold 23px "Segoe UI"; color: @text; }
    #metric { background: @base; border-radius: 10px; border: 1px solid @border; }
    #metricValue { color: @accent; font-size: 18px; font-weight: bold; }
    #statHeading { font-size: 16px; font-weight: bold; }
    #statNumber { font-size: 25px; font-weight: bold; color: @accent; }
    #statisticsPage QProgressBar { border: none; border-radius: 3px; background: @tint; }
    #statisticsPage QProgressBar::chunk { border-radius: 3px; background: @accent; }
    #heading { font-size: 22px; font-weight: bold; }
    #title { font-size: 20px; font-weight: bold; }
    #caption { color: @muted; font-size: 13px; }
    #small { color: @muted; font: 12px "Consolas"; }
    #empty { color: @muted; font-size: 16px; }
    #sideAction, #link, #gamePage, #editCover { color: @accent; border: none; padding: 0 4px; min-height: 26px; }
    #link:hover, #gamePage:hover, #editCover:hover { background: @tint; }
    QMenu { background: @base; border: 1px solid @border; padding: 4px; }
    QMenu::item { padding: 7px 18px; }
    QMenu::item:selected { background: @tint; }
    QLineEdit, QPushButton, QComboBox {
        border: 1px solid @border; background: @base; border-radius: 7px;
        padding: 0 12px; min-height: 34px;
    }
    QLineEdit { placeholder-text-color: @muted; selection-background-color: @accent; selection-color: @onAccent; }
    /* 箭头区和右内边距合计保持 28px，外框只由下拉框绘制。 */
    QComboBox { padding-right: 4px; }
    QComboBox::drop-down { border: none; width: 24px; }
    QComboBox::down-arrow {
        width: 8px; height: 4px;
        background: qconicalgradient(cx: 0.5, cy: 1, angle: 0,
            stop: 0.16 transparent, stop: 0.19 @muted, stop: 0.31 @muted, stop: 0.34 transparent);
    }
    QPushButton:hover, QComboBox:hover, QLineEdit:focus { border-color: @accent; }
    QComboBox:focus { border-color: @accent; }
    QPushButton { outline: none; }
    QPushButton:checked, QPushButton:pressed { background: @tint; color: @accent; border-color: @accent; }
    QPushButton#primary { background: @accent; border-color: @accent; color: @onAccent; font-weight: bold; }
    QPushButton#primary:hover { background: @hover; border-color: @hover; }
    QPushButton#primary:disabled { background: @window; border-color: @window; color: @muted; }
    QPushButton[keyboardFocus="true"]:focus {
        border: 2px solid @accent; padding: 0 11px; min-height: 32px;
    }
    QPushButton#primary[keyboardFocus="true"]:focus { border: 2px solid @text; }
    QPushButton#link[keyboardFocus="true"]:focus, QPushButton#gamePage[keyboardFocus="true"]:focus, QPushButton#editCover[keyboardFocus="true"]:focus {
        border: 2px solid @accent; padding: 0 2px; min-height: 22px;
    }
    QComboBox:focus, QLineEdit:focus, QListWidget:focus { outline: 2px solid @accent; outline-offset: -2px; }
    QComboBox QAbstractItemView { background: @base; selection-background-color: @tint; selection-color: @accent; }
    QTableWidget, QPlainTextEdit { background: palette(base); border: 1px solid @border; padding: 4px; }
    QTableWidget::item:selected, QListWidget::item:selected { background: @tint; color: @accent; }
    QHeaderView::section { padding: 7px; background: palette(base); color: @muted; border: none; }
    QScrollBar:vertical { width: 9px; background: transparent; }
    QScrollBar::handle:vertical { background: @handle; border-radius: 4px; min-height: 28px; }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
    QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
)qss";

QColor Mix(const QColor& from, const QColor& to, int weight)
{
    const auto channel = [weight](int a, int b)
    {
        return (a * (100 - weight) + b * weight + 50) / 100;
    };
    return QColor(channel(from.red(), to.red()), channel(from.green(), to.green()),
                  channel(from.blue(), to.blue()));
}

double Luminance(const QColor& color)
{
    // 列表滚动时每张卡片都要检查状态色，8 位通道的线性值只需计算一次。
    static const auto linear = []
    {
        std::array<double, 256> values;
        for (size_t i = 0; i < values.size(); ++i)
        {
            const double c = i / 255.0;
            values[i] = c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        }
        return values;
    }();
    return 0.2126 * linear[color.red()] + 0.7152 * linear[color.green()] + 0.0722 * linear[color.blue()];
}
} // namespace

QColor ReadableColor(const QColor& original, const QColor& background)
{
    // 同一颜色用作链接、焦点和选中框。只调整显示副本，保持用户保存的原色。
    const auto base = Luminance(background) + 0.05;
    const QColor end = base > 0.23 ? Qt::black : Qt::white;
    for (int amount = 0; amount < 100; amount += 4)
    {
        const auto adjusted = Mix(original, end, amount);
        const auto value = Luminance(adjusted) + 0.05;
        if (value >= base * 4.5 || base >= value * 4.5)
        {
            return adjusted;
        }
    }
    return end;
}

std::optional<CustomTheme> CustomTheme::Decode(const QByteArray& data)
{
    // 导入文件只描述两项颜色选择，不接受样式表、图片或外部资源。
    const auto fields = QJsonDocument::fromJson(data).object();
    const auto rgb = fields.value("accent").toString();
    static const QRegularExpression hex(R"(\A#[0-9a-fA-F]{6}\z)");
    if (fields.size() != 3 || fields.value("version").toDouble() != 1 || !fields.value("dark").isBool() ||
        !hex.match(rgb).hasMatch())
    {
        return std::nullopt;
    }
    return CustomTheme(fields.value("dark").toBool(), QColor(rgb));
}

QByteArray CustomTheme::Encode() const
{
    QJsonObject fields;
    fields.insert("version", 1);
    fields.insert("dark", dark);
    fields.insert("accent", accent.name());
    return QJsonDocument(fields).toJson(QJsonDocument::Compact);
}

QPalette CustomTheme::Palette() const
{
    const QColor surface(dark ? "#10141c" : "#f5f8fc");
    const QColor base(dark ? "#19212f" : "#ffffff");
    const QColor text(dark ? "#e1ebfa" : "#203652");
    const QColor tint = Mix(base, accent, dark ? 16 : 9);
    // 极浅或极深的强调色会让选中背景比普通背景更亮或更暗，按对比度最小的一项校正。
    const auto background =
        std::min({surface, base, tint},
                 [this](const QColor& a, const QColor& b)
                 {
                     return dark ? Luminance(a) > Luminance(b) : Luminance(a) < Luminance(b);
                 });
    const auto adjusted = ReadableColor(accent, background);
    const auto muted = ReadableColor(QColor(dark ? "#a6b9d1" : "#607894"), background);
    const QColor highlighted = dark ? Qt::black : Qt::white;
    auto palette = qApp->style()->standardPalette();
    palette.setColor(QPalette::Window, surface);
    palette.setColor(QPalette::Base, base);
    palette.setColor(QPalette::AlternateBase, tint);
    palette.setColor(QPalette::Button, base);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::PlaceholderText, muted);
    palette.setColor(QPalette::ToolTipBase, base);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::Link, adjusted);
    palette.setColor(QPalette::Accent, adjusted);
    palette.setColor(QPalette::Highlight, adjusted);
    palette.setColor(QPalette::HighlightedText, highlighted);
    return palette;
}

void ApplyTheme(QWidget& window, const QSettings& settings)
{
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
    const auto palette = theme.Palette();
    qApp->setPalette(palette);
    const auto accent = palette.color(QPalette::Accent);
    QString style = libraryStyle;
    style.replace("@window", palette.window().color().name())
        .replace("@base", palette.base().color().name())
        .replace("@text", palette.text().color().name())
        .replace("@muted", palette.placeholderText().color().name())
        .replace("@accent", accent.name())
        .replace("@onAccent", palette.highlightedText().color().name())
        .replace("@hover", Mix(accent, theme.dark ? Qt::white : Qt::black, 15).name())
        .replace("@tint", palette.alternateBase().color().name())
        .replace("@border", theme.dark ? "#394a63" : "#dce5f0")
        .replace("@handle", theme.dark ? "#415575" : "#cdd9e8");
    window.setStyleSheet(style);
    QPixmapCache::setCacheLimit((settings.value("performance", false).toBool() ? 12 : 48) * 1024);
}
