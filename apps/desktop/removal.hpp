#pragma once

#include "application/removal.hpp"
#include "components/widgets.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QMessageBox>

inline atri::Removal ConfirmRemoval(QWidget* parent, const QString& title, const QString& impact,
                                    bool canPropagate = true)
{
    QMessageBox dialog(QMessageBox::Warning, title, impact, QMessageBox::Yes | QMessageBox::Cancel, parent);
    dialog.setTextFormat(Qt::PlainText);
    SetRole(*dialog.button(QMessageBox::Yes), desktop::ButtonRole::Destructive);
    dialog.setDefaultButton(QMessageBox::Cancel);
    if (canPropagate)
    {
        dialog.setCheckBox(new QCheckBox(
            Ui("下次同步时也从允许上传的目标删除，其他设备同步后生效",
               "Also delete on targets that allow uploads at next sync. Other devices follow when synced.",
               "次の同期でアップロード可能な同期先からも削除し、他の端末には同期時に反映する")));
    }
    atri::Removal request;
    request.confirmed = dialog.exec() == QMessageBox::Yes;
    request.propagate = request.confirmed && canPropagate && dialog.checkBox()->isChecked();
    return request;
}
