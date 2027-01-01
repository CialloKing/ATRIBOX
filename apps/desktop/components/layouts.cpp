#include "layouts.hpp"
#include "widgets.hpp"

#include <QSettings>

namespace desktop
{
QSplitter* Columns(const QString& name)
{
    auto* columns = new QSplitter(Qt::Horizontal);
    columns->setObjectName(name);
    columns->setHandleWidth(7);
    columns->setChildrenCollapsible(false);
    return columns;
}

QWidget* Pane(QLayout* layout)
{
    auto* panel = new QWidget;
    layout->setContentsMargins(0, 0, 0, 0);
    panel->setLayout(layout);
    return panel;
}

void RememberWidths(QSplitter& columns, const QString& settingsFile, const QList<int>& defaults)
{
    const auto key = "panes/" + columns.objectName();
    auto* settings = new QSettings(settingsFile, QSettings::IniFormat, &columns);
    if (!columns.restoreState(settings->value(key).toByteArray()))
    {
        columns.setSizes(defaults);
    }
    // 仅记住手动拖动的结果，临时缩小窗口或隐藏预览不应覆盖偏好。
    QObject::connect(&columns, &QSplitter::splitterMoved, &columns,
                     [&columns, settings, key]
                     {
                         settings->setValue(key, columns.saveState());
                     });
}

Segments::Segments(Style style) : group(this), row_(this)
{
    const bool joined = style == Joined;
    setProperty("joined", joined);
    row_.setContentsMargins(joined ? QMargins(4, 4, 4, 4) : QMargins());
    row_.setSpacing(joined ? 2 : 6);
    row_.setAlignment(Qt::AlignCenter);
}

QPushButton* Segments::Add(const QString& text, const QString& name)
{
    auto* button = Button(text, name);
    button->setCheckable(true);
    group.addButton(button);
    row_.addWidget(button);
    return button;
}

QLabel* AddMetric(QBoxLayout* parent, const QString& name, const QString& value, const QString& hint,
                  MetricSize size)
{
    auto* card = new QFrame;
    card->setObjectName("metric");
    card->setProperty("card", true);
    auto* box = new QVBoxLayout(card);
    const bool compact = size == MetricSize::Compact;
    box->setContentsMargins(compact ? QMargins(14, 10, 14, 10) : QMargins(16, 12, 16, 12));
    if (!compact)
    {
        box->setSpacing(4);
    }
    box->addWidget(Label(name));
    // 首页的汇总在后台读取，调用者只需更新数值。
    auto* number = Label(value, compact ? TextRole::Metric : TextRole::LargeMetric);
    number->setToolTip(hint);
    box->addWidget(number);
    parent->addWidget(card, 1);
    return number;
}

QVBoxLayout* SetupCard(QFrame& card, const QString& title, QWidget* trailing, const QString& titleName)
{
    card.setProperty("card", true);
    auto* column = new QVBoxLayout(&card);
    column->setContentsMargins(18, 14, 18, 14);
    column->setSpacing(9);
    auto* row = new QHBoxLayout;
    row->addWidget(Label(title, TextRole::CardTitle, titleName), 1);
    if (trailing)
    {
        row->addWidget(trailing);
    }
    column->addLayout(row);
    return column;
}

QVBoxLayout* AddCard(QBoxLayout* parent, const QString& title, QWidget* trailing)
{
    auto* card = new QFrame;
    card->setObjectName("metric");
    auto* column = SetupCard(*card, title, trailing);
    parent->addWidget(card, 1);
    return column;
}

} // namespace desktop
