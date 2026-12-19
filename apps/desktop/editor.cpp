#include "game_list.hpp"
#include "library_window.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>

using namespace atri;

void LibraryWindow::EditGame(Action action)
{
    const auto* game = action == Action::Add ? nullptr : Current();
    if (!game && action != Action::Add)
    {
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(action == Action::Add    ? "添加作品"
                          : action == Action::Edit ? "编辑作品"
                                                   : "关联程序");
    dialog.setMinimumWidth(460);
    auto* form = new QFormLayout(&dialog);
    form->setContentsMargins(24, 24, 24, 24);
    form->setSpacing(16);
    auto* title = new QLineEdit;
    title->setPlaceholderText("作品标题");
    if (game)
    {
        title->setText(QString::fromStdString(game->title));
        title->setReadOnly(action == Action::Install);
    }
    form->addRow("标题", title);

    QComboBox status;
    QComboBox edition;
    QLineEdit program;
    if (action == Action::Edit)
    {
        AddStatuses(status);
        status.setCurrentIndex(status.findData(QString::fromStdString(game->status)));
        form->addRow("状态", &status);
    }
    else
    {
        edition.setEditable(true);
        edition.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        if (game)
        {
            for (const auto& version : game->editions)
            {
                edition.addItem(QString::fromStdString(version.name));
            }
        }
        else
        {
            edition.setEditText("默认版");
        }
        form->addRow("版本", &edition);
        program.setPlaceholderText(game ? "选择已安装的 .exe 文件" : "可选，稍后也能关联");
        auto* choose = new QPushButton("浏览…");
        choose->setAutoDefault(false);
        auto* row = new QHBoxLayout;
        row->addWidget(&program);
        row->addWidget(choose);
        form->addRow("程序", row);
        connect(choose, &QPushButton::clicked, &dialog,
                [&]()
                {
                    const auto path = QFileDialog::getOpenFileName(&dialog, "选择游戏程序", program.text(),
                                                                   "应用程序 (*.exe)");
                    if (!path.isEmpty())
                    {
                        program.setText(QDir::toNativeSeparators(path));
                        if (title->text().isEmpty())
                        {
                            title->setText(QFileInfo(path).completeBaseName());
                        }
                    }
                });
    }
    auto* buttons = new QDialogButtonBox;
    buttons->addButton("取消", QDialogButtonBox::RejectRole);
    auto* save = buttons->addButton("保存", QDialogButtonBox::AcceptRole);
    save->setObjectName("primary");
    save->setDefault(true);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto submit = [&]() -> Result<Game>
    {
        const auto name = title->text().trimmed().toStdString();
        const auto version = edition.currentText().trimmed().toStdString();
        const auto path = program.text().trimmed().toStdWString();
        if (action == Action::Add)
        {
            return library_.Add(name, version, path);
        }
        if (action == Action::Install)
        {
            return library_.Install(game->id, version, path, game->revision);
        }
        GameChanges changes;
        changes.expected_revision = game->revision;
        changes.title = name;
        changes.status = status.currentData().toString().toStdString();
        return library_.Update(game->id, changes);
    };

    std::string savedId;
    connect(buttons, &QDialogButtonBox::accepted, &dialog,
            [&]()
            {
                auto result = submit();
                if (const auto* error = std::get_if<Error>(&result))
                {
                    Report(*error);
                    // 旧表单不能自动覆盖其他入口刚写入的新修订。
                    if (error->code == "REVISION_CONFLICT" || error->code == "GAME_NOT_FOUND")
                    {
                        dialog.reject();
                    }
                    return;
                }
                savedId = std::get<Game>(result).id;
                dialog.accept();
            });
    if (dialog.exec() == QDialog::Accepted && action == Action::Add)
    {
        ClearFilters();
    }
    Refresh(savedId);
}

void LibraryWindow::RemoveGame()
{
    const auto* game = Current();
    if (!game)
    {
        return;
    }
    const auto preview = library_.Remove(game->id, game->revision, true, false);
    if (const auto* error = std::get_if<Error>(&preview))
    {
        Report(*error);
        Refresh();
        return;
    }
    const auto& target = std::get<Game>(preview);
    QMessageBox dialog(QMessageBox::Question, "移出游戏库",
                       "将「" + QString::fromStdString(target.title) + "」移出游戏库？",
                       QMessageBox::NoButton, this);
    dialog.setTextFormat(Qt::PlainText);
    dialog.setInformativeText("将解除该作品的所有安装关联，保留游戏文件和存档。\n\n" +
                              QString::fromStdString(target.id));
    dialog.setDefaultButton(dialog.addButton("取消", QMessageBox::RejectRole));
    const auto* remove = dialog.addButton("移出", QMessageBox::DestructiveRole);
    dialog.exec();
    if (dialog.clickedButton() == remove)
    {
        const auto result = library_.Remove(target.id, target.revision, false, true);
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
        }
        Refresh();
    }
}
