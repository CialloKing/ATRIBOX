#include "appearance.hpp"
#include "motion.hpp"
#include "widgets.hpp"

#include <QAbstractButton>
#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QEvent>
#include <QFocusEvent>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QProxyStyle>
#include <QPushButton>
#include <QRegularExpression>
#include <QResource>
#include <QStyle>
#include <QStyleOption>
#include <QStyledItemDelegate>
#include <QToolButton>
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

// 独立窗口和运行时创建的对话框都应得到相同的键盘焦点提示。
void UpdateFocus(QObject* watched, QEvent* event)
{
    const bool focusIn = event->type() == QEvent::FocusIn;
    // 点回已有焦点的按钮或点击空白处都不会触发新的 FocusIn。
    auto* button = qobject_cast<QPushButton*>(focusIn ? watched : QApplication::focusWidget());
    if (!button)
    {
        return;
    }
    const auto reason = focusIn ? static_cast<QFocusEvent*>(event)->reason() : Qt::MouseFocusReason;
    const bool keyboard =
        reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason || reason == Qt::ShortcutFocusReason;
    if (button->property("keyboardFocus").toBool() != keyboard)
    {
        button->setProperty("keyboardFocus", keyboard);
        button->style()->unpolish(button);
        button->style()->polish(button);
        button->update();
    }
}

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
        // 成员按钮和 Qt 生成的标准按钮也经过这里。保留控件显式指定的光标。
        if (!widget->testAttribute(Qt::WA_SetCursor) &&
            (qobject_cast<QPushButton*>(widget) || qobject_cast<QToolButton*>(widget)))
        {
            widget->setCursor(Qt::PointingHandCursor);
        }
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
        if (event->type() == QEvent::FocusIn || event->type() == QEvent::MouseButtonPress)
        {
            UpdateFocus(object, event);
        }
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
            const auto role = box->buttonRole(button);
            if (role == QDialogButtonBox::DestructiveRole)
            {
                SetRole(*button, desktop::ButtonRole::Destructive);
            }
            else if (!assigned && (role == QDialogButtonBox::AcceptRole ||
                                   role == QDialogButtonBox::YesRole || role == QDialogButtonBox::ApplyRole))
            {
                if (!button->property("role").isValid())
                {
                    SetRole(*button, desktop::ButtonRole::Primary);
                }
                assigned = true;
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

CustomTheme CustomTheme::Dark()
{
    return CustomTheme(true, QColor("#69b5ff"));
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

void ApplyWidgetTheme(const CustomTheme& theme, bool animations, const QString& pageStyle)
{
    if (qApp->styleSheet().isEmpty())
    {
        qApp->setStyle(new ControlStyle);
    }
    motion::Configure(animations);
    const auto palette = theme.Palette();
    qApp->setPalette(palette);
    const auto accent = palette.color(QPalette::Accent);
    const auto danger = ReadableColor(QColor(theme.dark ? "#ff9197" : "#bd3040"), palette.window().color());
    // 只使用编译时打包的样式，页面与公共控件共用同一套调色板。
    QString style = QString::fromUtf8(QResource(":/controls.qss").uncompressedData()) + pageStyle;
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
}
