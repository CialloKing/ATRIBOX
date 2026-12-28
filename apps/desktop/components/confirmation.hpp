#pragma once

#include "widgets.hpp"

#include <QMessageBox>

namespace desktop
{
// 消息中的路径和远端内容均按原文显示。按钮的视觉角色不能改变回车默认取消的约定。
class Confirmation final : public QMessageBox
{
  public:
    Confirmation(Icon icon, const QString& title, const QString& message, QWidget* parent)
        : QMessageBox(icon, title, message, Yes | Cancel, parent)
    {
        setTextFormat(Qt::PlainText);
        setDefaultButton(Cancel);
    }
};

inline bool Confirm(QWidget* parent, const QString& title, const QString& message,
                    ButtonRole role = ButtonRole::Primary)
{
    Confirmation prompt(QMessageBox::Question, title, message, parent);
    SetRole(*prompt.button(QMessageBox::Yes), role);
    return prompt.exec() == QMessageBox::Yes;
}
} // namespace desktop
