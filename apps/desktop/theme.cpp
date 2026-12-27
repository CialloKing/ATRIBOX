#include "theme.hpp"
#include "motion.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPixmapCache>
#include <QProxyStyle>
#include <QRegularExpression>
#include <QSettings>
#include <QStyle>
#include <QStyleHints>
#include <QStyleOption>
#include <QStyledItemDelegate>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cmath>

namespace
{
// 展开列表时键盘高亮可以移动，勾选标记始终跟随已经提交的值。
class ChoiceDelegate final : public QStyledItemDelegate
{
  public:
    explicit ChoiceDelegate(QComboBox* owner) : QStyledItemDelegate(owner), owner_(owner)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        return (QStyledItemDelegate::sizeHint(option, index) + QSize(32, 8)).expandedTo(QSize(0, 34));
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        auto item = option;
        const bool current = index.row() == owner_->currentIndex();
        const bool hover = item.state & (QStyle::State_Selected | QStyle::State_MouseOver);
        const auto accent = item.palette.color(QPalette::Accent);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (current || hover)
        {
            painter->setPen(Qt::NoPen);
            painter->setBrush(current ? item.palette.alternateBase() : item.palette.window());
            painter->drawRoundedRect(item.rect.adjusted(0, 1, 0, -1), 6, 6);
        }
        if (current)
        {
            item.palette.setColor(QPalette::Text, accent);
            painter->setPen(QPen(accent, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter->translate(item.rect.right() - 14, item.rect.center().y());
            painter->drawPolyline(QPolygon() << QPoint(-4, 0) << QPoint(-1, 3) << QPoint(4, -4));
        }
        painter->restore();
        item.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver | QStyle::State_HasFocus);
        item.rect.adjust(6, 0, -24, 0);
        QStyledItemDelegate::paint(painter, item, index);
    }

  private:
    QComboBox* owner_;
};

// 用 Fusion 提供键盘、焦点和可访问性行为，只替换需要随主题绘制的指示器。
class ControlStyle final : public QProxyStyle
{
  public:
    ControlStyle() : QProxyStyle("Fusion")
    {
        qApp->installEventFilter(this);
    }

    void polish(QWidget* widget) override
    {
        QProxyStyle::polish(widget);
        if (auto* combo = qobject_cast<QComboBox*>(widget))
        {
            combo->setAttribute(Qt::WA_Hover);
            if (!qobject_cast<QStyledItemDelegate*>(combo->itemDelegate()))
            {
                combo->setItemDelegate(new ChoiceDelegate(combo));
            }
        }
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption* option, const QSize& size,
                           const QWidget* widget) const override
    {
        if (type == CT_ComboBox)
        {
            return QSize(size.width() + 48, qMax(36, size.height() + 8));
        }
        return QProxyStyle::sizeFromContents(type, option, size, widget);
    }

    QRect subControlRect(ComplexControl control, const QStyleOptionComplex* option, SubControl part,
                         const QWidget* widget) const override
    {
        if (control == CC_ComboBox && (part == SC_ComboBoxArrow || part == SC_ComboBoxEditField))
        {
            const auto rect = option->rect;
            const auto field = part == SC_ComboBoxArrow ? rect.adjusted(rect.width() - 32, 0, 0, 0)
                                                        : rect.adjusted(12, 2, -32, -2);
            return visualRect(option->direction, rect, field);
        }
        return QProxyStyle::subControlRect(control, option, part, widget);
    }

    void drawComplexControl(ComplexControl control, const QStyleOptionComplex* option, QPainter* painter,
                            const QWidget* widget) const override
    {
        if (control != CC_ComboBox)
        {
            QProxyStyle::drawComplexControl(control, option, painter, widget);
            return;
        }
        // 编辑框、文字和箭头共用一条轮廓，避免鼠标跨过子控件时局部边框变色。
        const auto& palette = option->palette;
        const bool enabled = option->state & State_Enabled;
        const bool open = option->state & State_On;
        const bool focus = enabled && (open || option->state & State_HasFocus);
        const bool hover = enabled && (option->state & State_MouseOver);
        const auto accent = palette.color(QPalette::Accent);
        const auto muted = palette.placeholderText().color();
        const auto edge = focus ? accent : hover ? muted : palette.mid().color();
        const qreal width = focus ? 2 : 1;
        const auto rect = QRectF(option->rect).adjusted(width / 2, width / 2, -width / 2, -width / 2);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(edge, width));
        painter->setBrush(enabled ? palette.base() : palette.window());
        painter->drawRoundedRect(rect, 8, 8);
        painter->translate(QRectF(subControlRect(control, option, SC_ComboBoxArrow, widget)).center());
        if (open)
        {
            painter->rotate(180);
        }
        painter->setPen(QPen(focus ? accent : muted, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter->drawPolyline(QPolygon() << QPoint(-4, -2) << QPoint(0, 2) << QPoint(4, -2));
        painter->restore();
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() != QEvent::Show)
        {
            return false;
        }
        auto* box = qobject_cast<QDialogButtonBox*>(object);
        if (!box)
        {
            return false;
        }
        // 视觉层级与回车默认动作分离，危险确认仍可默认聚焦“取消”。
        bool assigned = false;
        for (auto* button : box->buttons())
        {
            const auto previous = button->property("role");
            const auto role = box->buttonRole(button);
            if (role == QDialogButtonBox::DestructiveRole)
            {
                button->setProperty("role", "destructive");
            }
            else if (!assigned && (role == QDialogButtonBox::AcceptRole ||
                                   role == QDialogButtonBox::YesRole || role == QDialogButtonBox::ApplyRole))
            {
                if (!button->property("role").isValid())
                {
                    button->setProperty("role", "primary");
                }
                assigned = true;
            }
            if (previous != button->property("role"))
            {
                button->style()->unpolish(button);
                button->style()->polish(button);
                button->update();
            }
        }
        return false;
    }

    int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
                  QStyleHintReturn* data) const override
    {
        if (!motion::Enabled() && (hint == SH_Widget_Animate || hint == SH_Widget_Animation_Duration))
        {
            return 0;
        }
        return QProxyStyle::styleHint(hint, option, widget, data);
    }

    int pixelMetric(PixelMetric metric, const QStyleOption* option, const QWidget* widget) const override
    {
        if (metric == PM_IndicatorWidth || metric == PM_IndicatorHeight ||
            metric == PM_ExclusiveIndicatorWidth || metric == PM_ExclusiveIndicatorHeight)
        {
            if (widget && widget->property("settingSwitch").toBool())
            {
                return metric == PM_IndicatorWidth ? 40 : 22;
            }
            return 18;
        }
        return QProxyStyle::pixelMetric(metric, option, widget);
    }

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                       const QWidget* widget) const override
    {
        if (element != PE_IndicatorCheckBox && element != PE_IndicatorRadioButton)
        {
            QProxyStyle::drawPrimitive(element, option, painter, widget);
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const auto& palette = option->palette;
        const bool checked = option->state & (State_On | State_NoChange);
        const auto accent = palette.color(QPalette::Accent);
        const auto muted = palette.color(QPalette::PlaceholderText);
        const auto edge = checked || option->state & (State_MouseOver | State_HasFocus) ? accent : muted;
        // 选中行会把文字改成强调色。标记要沿用主题为强调色底板配好的前景色。
        const auto mark = qApp->palette().highlightedText().color();
        const auto rect = QRectF(option->rect).adjusted(1, 1, -1, -1);
        if (!(option->state & State_Enabled))
        {
            painter->setOpacity(0.5);
        }
        painter->setPen(QPen(edge, 1.5));
        painter->setBrush(checked ? accent : palette.base().color());
        if (widget && widget->property("settingSwitch").toBool())
        {
            const auto position = widget->property("switchPosition");
            const qreal fraction = position.isValid() ? position.toReal() : checked ? 1.0 : 0.0;
            const auto radius = rect.height() / 2;
            painter->drawRoundedRect(rect, radius, radius);
            painter->setPen(Qt::NoPen);
            painter->setBrush(checked ? mark : muted);
            painter->drawEllipse(
                QPointF(rect.left() + radius + fraction * (rect.width() - rect.height()), rect.center().y()),
                radius - 3, radius - 3);
        }
        else if (element == PE_IndicatorRadioButton)
        {
            painter->drawEllipse(rect);
            if (checked)
            {
                painter->setPen(Qt::NoPen);
                painter->setBrush(mark);
                painter->drawEllipse(rect.center(), 3.5, 3.5);
            }
        }
        else
        {
            painter->drawRoundedRect(rect, 4, 4);
            if (checked)
            {
                painter->translate(rect.center());
                painter->setPen(QPen(mark, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                if (option->state & State_NoChange)
                {
                    painter->drawLine(-4, 0, 4, 0);
                }
                else
                {
                    painter->drawPolyline(QPolygon() << QPoint(-4, 0) << QPoint(-1, 3) << QPoint(4, -3));
                }
            }
        }
        painter->restore();
    }
};

const auto libraryStyle = R"qss(
    QWidget { font-family: "Microsoft YaHei UI"; font-size: 14px; color: @text; }
    #window, QDialog, QListWidget, QScrollArea { background: @window; border: none; }
    #header { background: @chrome; border-bottom: 1px solid @border; }
    #sidebar { background: @chrome; border-right: 1px solid @border; }
    #sidebar QListWidget { background: transparent; }
    /* Qt 默认按文字区域画焦点框。整行预留边框，切换焦点时文字和行高保持不变。 */
    #sidebar QListWidget:focus { outline: none; }
    #sidebar QListWidget::item {
        padding: 8px 4px; border: 1px solid transparent; border-radius: 6px;
    }
    #sidebar QListWidget::item:focus { border-color: @accent; }
    #divider { background: @border; }
    #sidebar QPushButton[navigation="true"] {
        padding: 0; border: 2px solid transparent; border-radius: 8px; background: transparent; min-height: 36px;
    }
    #sidebar QPushButton[navigation="true"]:checked { background: @tint; }
    #sidebar #toggleCollections:checked { background: transparent; }
    #sidebar QPushButton[navigation="true"]:hover, #sidebar #toggleCollections:hover { background: @tint; }
    #sidebar QPushButton[navigation="true"][keyboardFocus="true"]:focus { border-color: @accent; }
    #viewSwitch { background: @base; border: 1px solid @border; border-radius: 9px; }
    #viewSwitch QPushButton {
        min-height: 26px; padding: 0 10px; border: 1px solid transparent; border-radius: 6px; background: transparent;
    }
    #viewSwitch QPushButton:hover { background: @chrome; }
    #viewSwitch QPushButton:checked { background: @tint; color: @accent; font-weight: bold; }
    #viewSwitch QPushButton[keyboardFocus="true"]:focus { border-color: @accent; }
    /* 样式表会重设按钮的最小高度。28px 内容加两侧边框与 30px 的宽度一致。 */
    #cardTools QPushButton { min-height: 28px; padding: 0; border-radius: 15px; }
    #cardTools QPushButton:hover { background: @tint; border-color: @accent; }
    #cardTools #quickPlay { background: @accent; color: @onAccent; border-color: @accent; }
    #cardTools #quickPlay:hover { background: @hover; }
    #addGame, #addMenu { background: @accent; color: @onAccent; border: none;
        min-height: 36px; font-weight: bold; }
    #addGame { padding: 0 12px; border-top-left-radius: 8px; border-bottom-left-radius: 8px; }
    #addMenu { border-left: 1px solid @divider; border-top-right-radius: 8px; border-bottom-right-radius: 8px; }
    #addGame:hover, #addMenu:hover, #addMenu:pressed { background: @hover; }
    #addGame:focus, #addMenu:focus { outline: 2px solid @text; outline-offset: -2px; }
    #addMenu::menu-indicator, #headerMore::menu-indicator { image: none; width: 0; height: 0; }
    #headerMore, #navigateBack { padding: 0; background: transparent; border-color: transparent; }
    #headerMore:hover, #navigateBack:hover { background: @tint; }
    QSplitter::handle { background: @border; }
    QSplitter::handle:hover { background: @accent; }
    #panel { background: @base; border-left: 1px solid @border; }
    QTabWidget::pane { border: none; background: @base; }
    QTabBar { background: transparent; }
    QTabBar::tab { color: @muted; padding: 8px 14px; border-bottom: 3px solid @border; }
    QTabBar::tab:hover { color: @text; background: @tint; }
    QTabBar::tab:selected { color: @accent; font-weight: bold; }
    #tabIndicator { background: @accent; border-radius: 1px; }
    QTabBar::tab:disabled { color: @muted; }
    #detailTabs QListWidget { background: @base; }
    #detailTabs QListWidget::item { padding: 6px; }
    #launchOptions { padding: 0; background: @tint; }
    #settingsTabs::pane { background: @window; }
    #settingsCategories { border-right: 1px solid @border; }
    #settingsCategories QPushButton {
        text-align: left; border: 1px solid transparent; background: transparent; padding: 0 10px;
    }
    #settingsCategories QPushButton:hover, #settingsCategories QPushButton:checked {
        color: @accent; background: @tint;
    }
    #settingsCategories QPushButton:checked { font-weight: bold; }
    #settingsCategories QPushButton[keyboardFocus="true"]:focus { border-color: @accent; }
    #settingsHeading { color: @muted; font-weight: bold; }
    #settingsCard { background: @base; border: 1px solid @border; border-radius: 12px; }
    #settingsCard QPushButton[role="tertiary"] { padding: 0 2px; }
    #settingsCard QCheckBox { spacing: 0; }
    #settingsFooter QPushButton { min-width: 64px; }
    QFrame[accountPanel="true"] { background: @base; border: 1px solid @border; border-radius: 10px; }
    QLabel#accountTitle { font-size: 17px; font-weight: bold; }
    #settingsTabs QPushButton:disabled, #useMetadataCover:disabled { color: @muted; background: @window; }
    #notification { background: @accent; color: @onAccent; padding: 10px 20px; border-radius: 8px; }
    #brand { font: bold 17px "Segoe UI"; color: @text; }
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
    #sideAction, #link, #gamePage, #editCover { background: transparent; color: @accent; border: none; padding: 0 4px; min-height: 26px; }
    #link:hover, #gamePage:hover, #editCover:hover { background: @tint; }
    #sideAction { color: @text; min-height: 30px; }
    #sideAction:hover { background: @tint; color: @accent; }
    QToolTip { background: @base; color: @text; padding: 5px 8px; border: 1px solid @border; }
    QDialogButtonBox { background: transparent; }
    QCheckBox, QRadioButton { spacing: 8px; min-height: 24px; }
    QCheckBox:hover, QRadioButton:hover { color: @accent; }
    QMenu { background: @base; border: 1px solid @border; padding: 4px; }
    QMenu::separator { height: 1px; background: @border; margin: 4px 6px; }
    QMenu::item { padding: 7px 22px; border-radius: 5px; }
    QMenu::item:selected { background: @tint; }
    QLineEdit, QPushButton, QAbstractSpinBox {
        border: 1px solid @border; background: @base; border-radius: 7px;
        padding: 0 12px; min-height: 34px;
    }
    QLineEdit { placeholder-text-color: @muted; selection-background-color: @accent; selection-color: @onAccent; }
    QAbstractSpinBox { padding-right: 20px; }
    QComboBox QLineEdit, QComboBox QLineEdit:focus, QAbstractSpinBox QLineEdit {
        padding: 0; min-height: 0; border: none; background: transparent; outline: none;
    }
    QAbstractSpinBox:focus { border-color: @accent; }
    QAbstractSpinBox::up-button, QAbstractSpinBox::down-button { width: 24px; border: none; margin-right: 2px; }
    QAbstractSpinBox::up-arrow {
        width: 8px; height: 4px;
        background: qconicalgradient(cx: 0.5, cy: 0, angle: 180,
            stop: 0.16 transparent, stop: 0.19 @muted, stop: 0.31 @muted, stop: 0.34 transparent);
    }
    QAbstractSpinBox::down-arrow {
        width: 8px; height: 4px;
        background: qconicalgradient(cx: 0.5, cy: 1, angle: 0,
            stop: 0.16 transparent, stop: 0.19 @muted, stop: 0.31 @muted, stop: 0.34 transparent);
    }
    QPushButton:hover, QLineEdit:focus { border-color: @accent; }
    QPushButton { outline: none; }
    QPushButton:checked, QPushButton:pressed { background: @tint; color: @accent; border-color: @accent; }
    QPushButton[playStatus="true"] { padding: 0 7px; min-width: 50px; min-height: 30px; }
    QPushButton[playStatus="true"]:checked { background: @accent; color: @onAccent; font-weight: bold; }
    QPushButton[playStatus="true"][keyboardFocus="true"]:focus { padding: 0 6px; min-height: 28px; border-color: @text; }
    QPushButton[role="tertiary"] { background: transparent; color: @accent; border-color: transparent; }
    QPushButton[role="tertiary"]:hover { background: @tint; }
    QPushButton[role="destructive"] { background: transparent; color: @danger; border-color: @danger; }
    QPushButton[role="destructive"]:hover, QPushButton[role="destructive"]:pressed { background: @warning; }
    QPushButton[role="primary"], QPushButton#primary { background: @accent; border-color: @accent; color: @onAccent; font-weight: bold; }
    QPushButton[role="primary"]:hover, QPushButton#primary:hover { background: @hover; border-color: @hover; }
    QPushButton:disabled, QPushButton[role]:disabled, QPushButton#primary:disabled,
    QLineEdit:disabled, QAbstractSpinBox:disabled { background: @window; border-color: @border; color: @muted; }
    QCheckBox:disabled, QRadioButton:disabled, QMenu::item:disabled { color: @muted; }
    QPushButton[keyboardFocus="true"]:focus {
        border: 2px solid @accent; padding: 0 11px; min-height: 32px;
    }
    QPushButton[role="primary"][keyboardFocus="true"]:focus, QPushButton#primary[keyboardFocus="true"]:focus { border: 2px solid @text; }
    QPushButton#link[keyboardFocus="true"]:focus, QPushButton#gamePage[keyboardFocus="true"]:focus, QPushButton#editCover[keyboardFocus="true"]:focus {
        border: 2px solid @accent; padding: 0 2px; min-height: 22px;
    }
    QLineEdit:focus, QListWidget:focus { outline: 2px solid @accent; outline-offset: -2px; }
    QComboBox:disabled { color: @muted; }
    QComboBox QAbstractItemView { background: @base; border: 1px solid @border;
        padding: 4px; border-radius: 8px; outline: none; }
    QTableView, QTreeView, QPlainTextEdit, QTextEdit { background: @base; border: 1px solid @border;
        border-radius: 6px; padding: 4px; gridline-color: @border; }
    QTableView::item:selected, QTreeView::item:selected, QListWidget::item:selected { background: @tint; color: @accent; }
    QHeaderView, QTableCornerButton::section { background: @base; border: none; }
    QHeaderView::section { padding: 7px; background: @base; color: @muted; border: none; border-bottom: 1px solid @border; }
    QProgressBar { border: 1px solid @border; border-radius: 5px; background: @tint; text-align: center; }
    QProgressBar::chunk { border-radius: 4px; background: @accent; }
    QScrollBar:horizontal { height: 9px; background: transparent; }
    QScrollBar::handle:horizontal { background: @handle; border-radius: 4px; min-width: 28px; }
    QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
    QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal { background: none; }
    QScrollBar::handle:hover { background: @muted; }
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
    palette.setColor(QPalette::Mid, QColor(dark ? "#394a63" : "#dce5f0"));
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

void ApplyTheme(const QSettings& settings)
{
    if (qApp->styleSheet().isEmpty())
    {
        qApp->setStyle(new ControlStyle);
    }
    const bool performance = settings.value("performance", false).toBool();
    motion::Configure(!performance && settings.value("animation", true).toBool());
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
    const auto danger = ReadableColor(QColor(theme.dark ? "#ff9197" : "#bd3040"), palette.window().color());
    QString style = libraryStyle;
    style.replace("@window", palette.window().color().name())
        .replace("@chrome", Mix(palette.window().color(), palette.base().color(), 50).name())
        .replace("@divider", Mix(accent, palette.highlightedText().color(), 23).name())
        .replace("@danger", danger.name())
        .replace("@warning", Mix(palette.base().color(), danger, 9).name())
        .replace("@base", palette.base().color().name())
        .replace("@text", palette.text().color().name())
        .replace("@muted", palette.placeholderText().color().name())
        .replace("@accent", accent.name())
        .replace("@onAccent", palette.highlightedText().color().name())
        .replace("@hover", Mix(accent, theme.dark ? Qt::white : Qt::black, 15).name())
        .replace("@tint", palette.alternateBase().color().name())
        .replace("@border", palette.mid().color().name())
        .replace("@handle", theme.dark ? "#415575" : "#cdd9e8");
    // 菜单和提示框有独立顶层窗口，统一从应用继承主题。
    if (qApp->styleSheet() != style)
    {
        qApp->setStyleSheet(style);
    }
    QPixmapCache::setCacheLimit((performance ? 12 : 48) * 1024);
}
