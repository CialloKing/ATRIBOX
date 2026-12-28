#pragma once

#include <QAbstractItemView>
#include <QLabel>
#include <QPushButton>

class QLineEdit;
class QTableView;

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
// 扫描结果允许编辑。预览表只禁用单元格编辑器，勾选框和内嵌下拉框仍可操作。
void SetupTable(QTableView& table);
void SetupRowPreview(QTableView& table,
                     QAbstractItemView::SelectionMode mode = QAbstractItemView::SingleSelection);
} // namespace desktop
