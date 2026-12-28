#pragma once

#include "widgets.hpp"

#include <QMessageBox>

namespace desktop
{
// 消息中的路径和远端内容均按原文显示。回车默认拒绝，保留调用方的“取消”或“否”语义。
class Confirmation final : public QMessageBox
{
  public:
    Confirmation(Icon icon, const QString& title, const QString& message, QWidget* parent,
                 StandardButton negative = Cancel)
        : QMessageBox(icon, title, {}, NoButton, parent)
    {
        setTextFormat(Qt::PlainText);
        setText(message);
        const auto fallback = negative == No ? No : Cancel;
        setStandardButtons(Yes | fallback);
        setDefaultButton(fallback);
    }
};

inline bool Confirm(QWidget* parent, const QString& title, const QString& message,
                    ButtonRole role = ButtonRole::Primary,
                    QMessageBox::StandardButton negative = QMessageBox::Cancel)
{
    Confirmation prompt(QMessageBox::Question, title, message, parent, negative);
    SetRole(*prompt.button(QMessageBox::Yes), role);
    return prompt.exec() == QMessageBox::Yes;
}
} // namespace desktop
