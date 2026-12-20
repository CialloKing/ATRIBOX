#pragma once

#include <QDialog>

class TaskDialog final : public QDialog
{
  public:
    using QDialog::QDialog;
    void reject() override
    {
        // 执行期间不能通过 Esc 关闭进度窗口，避免误以为操作已取消。
        if (isEnabled())
        {
            QDialog::reject();
        }
    }
};
