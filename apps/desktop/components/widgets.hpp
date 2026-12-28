#pragma once

#include <QLabel>
#include <QPushButton>

class QLineEdit;

namespace desktop
{
enum class ButtonRole
{
    Normal,
    Primary,
    Tertiary,
    Destructive,
    Link,
    SideAction
};

enum class TextRole
{
    Body,
    Caption,
    Heading,
    Title,
    Small,
    Empty,
    CardTitle,
    Metric,
    LargeMetric
};

// 样式独立于 objectName。栈上控件、成员控件和对话框的标准按钮也可直接使用。
void SetRole(QAbstractButton& button, ButtonRole role);
void SetRole(QLabel& label, TextRole role);

QPushButton* Button(const QString& text, const QString& name = {}, ButtonRole role = ButtonRole::Normal);
QPushButton* ActionButton(QAction& action, const QString& name = {}, ButtonRole role = ButtonRole::Normal);
QLabel* Label(const QString& text, TextRole role = TextRole::Caption, const QString& name = {});
void SetupMessage(QLabel& label, TextRole role = TextRole::Body);
QLabel* Message(const QString& text, TextRole role = TextRole::Body, const QString& name = {});
QLabel* Caption(const QString& text = {});
QWidget* Divider();
void SetupSearch(QLineEdit& field, const QString& placeholder, const QString& accessibleName = {});
} // namespace desktop
