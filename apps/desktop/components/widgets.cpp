#include "widgets.hpp"
#include "feedback.hpp"

#include <QAction>
#include <QLineEdit>
#include <QStyle>
#include <QTableView>

namespace desktop
{
namespace
{
void SetStyleProperty(QWidget& widget, const char* key, const QVariant& value)
{
    if (widget.property(key) == value)
    {
        return;
    }
    widget.setProperty(key, value);
    // Qt 不会在动态属性改变后重算样式。尚未显示的控件由 Qt 在首次布局时处理。
    if (widget.testAttribute(Qt::WA_WState_Polished))
    {
        widget.style()->unpolish(&widget);
        widget.style()->polish(&widget);
        widget.updateGeometry();
        widget.update();
    }
}

QVariant StyleName(ButtonRole role)
{
    switch (role)
    {
    case ButtonRole::Normal:
        return {};
    case ButtonRole::Primary:
        return "primary";
    case ButtonRole::Tertiary:
        return "tertiary";
    case ButtonRole::Destructive:
        return "destructive";
    case ButtonRole::Link:
        return "link";
    case ButtonRole::SideAction:
        return "sideAction";
    }
    Q_UNREACHABLE();
}

QVariant StyleName(TextRole role)
{
    switch (role)
    {
    case TextRole::Body:
        return {};
    case TextRole::Caption:
        return "caption";
    case TextRole::Heading:
        return "heading";
    case TextRole::Title:
        return "title";
    case TextRole::Small:
        return "small";
    case TextRole::Empty:
        return "empty";
    case TextRole::CardTitle:
        return "cardTitle";
    case TextRole::Metric:
        return "metric";
    case TextRole::LargeMetric:
        return "largeMetric";
    }
    Q_UNREACHABLE();
}
} // namespace

void SetRole(QAbstractButton& button, ButtonRole role)
{
    SetStyleProperty(button, "role", StyleName(role));
}

void SetRole(QLabel& label, TextRole role)
{
    SetStyleProperty(label, "textRole", StyleName(role));
}

QPushButton* Button(const QString& text, const QString& name, ButtonRole role)
{
    auto* button = new QPushButton(text);
    button->setCursor(Qt::PointingHandCursor);
    button->setObjectName(name);
    SetRole(*button, role);
    return button;
}

QPushButton* ActionButton(QAction& action, const QString& name, ButtonRole role)
{
    auto* button = Button({}, name, role);
    // 页面和菜单共用同一条命令。可见性由布局决定，按钮只跟随文案、图标和可用性。
    const auto update = [&action, button]
    {
        button->setEnabled(action.isEnabled());
        button->setText(action.text());
        button->setIcon(action.icon());
    };
    QObject::connect(&action, &QAction::changed, button, update);
    QObject::connect(button, &QPushButton::clicked, &action, &QAction::trigger);
    update();
    return button;
}

QLabel* Label(const QString& text, TextRole role, const QString& name)
{
    auto* label = new QLabel;
    // 作品名和外部资料可能包含类似 HTML 的文本，不能让 QLabel 自动解释。
    label->setTextFormat(Qt::PlainText);
    label->setText(text);
    label->setObjectName(name);
    SetRole(*label, role);
    return label;
}

void SetupMessage(QLabel& label, TextRole role)
{
    label.setTextFormat(Qt::PlainText);
    label.setWordWrap(true);
    SetRole(label, role);
}

QLabel* Message(const QString& text, TextRole role, const QString& name)
{
    auto* label = new QLabel;
    SetupMessage(*label, role);
    label->setText(text);
    label->setObjectName(name);
    return label;
}

QLabel* Caption(const QString& text)
{
    return Message(text, TextRole::Caption);
}

QWidget* Divider()
{
    auto* line = new QWidget;
    line->setObjectName("divider");
    line->setFixedHeight(1);
    return line;
}

void SetupSearch(QLineEdit& field, const QString& placeholder, const QString& accessibleName)
{
    field.addAction(Symbol(Glyph::Search), QLineEdit::LeadingPosition);
    field.setClearButtonEnabled(true);
    field.setPlaceholderText(placeholder);
    field.setAccessibleName(accessibleName.isEmpty() ? placeholder : accessibleName);
}

void SetupTable(QTableView& table)
{
    table.setShowGrid(false);
    table.setAlternatingRowColors(true);
}

void SetupRowPreview(QTableView& table, QAbstractItemView::SelectionMode mode)
{
    SetupTable(table);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSelectionMode(mode);
}
} // namespace desktop
