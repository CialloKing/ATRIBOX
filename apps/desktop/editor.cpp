#include "game_list.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>

using namespace atri;

void LibraryWindow::RelocateProgram()
{
    const auto installation = programs_->currentData().toString().toStdString();
    if (!Current() || installation.empty())
    {
        Report(Error(3, "INSTALLATION_NOT_FOUND",
                     Ui("请先选择要重新定位的安装实例", "Choose an installation first",
                        "インストール先を選択してください")));
        return;
    }
    const auto game = *Current();
    const auto file = QFileDialog::getOpenFileName(
        this, Ui("选择移动后的程序", "Locate program", "移動先のプログラム"), QString(),
        Ui("应用程序 (*.exe)", "Applications (*.exe)", "アプリ (*.exe)"));
    if (file.isEmpty())
    {
        return;
    }
    const auto proposed =
        library_.Relocate(game.id, installation, file.toStdWString(), game.revision, true, false);
    if (const auto* error = std::get_if<Error>(&proposed))
    {
        Report(*error);
        return;
    }
    QMessageBox prompt(QMessageBox::Question, Ui("重新定位", "Relocate", "再指定"),
                       Ui("更新安装路径并保留原有记录？", "Update the path and keep existing records?",
                          "記録を残してパスを更新しますか？"),
                       QMessageBox::Yes | QMessageBox::Cancel, this);
    prompt.setDefaultButton(QMessageBox::Cancel);
    prompt.setTextFormat(Qt::PlainText);
    prompt.setInformativeText(programs_->currentData(Qt::ToolTipRole).toString() + "\n→ " +
                              QFileInfo(file).canonicalFilePath());
    if (prompt.exec() == QMessageBox::Yes)
    {
        const auto result =
            library_.Relocate(game.id, installation, file.toStdWString(), game.revision, false, true);
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
        }
        Refresh(game.id);
    }
}

void LibraryWindow::EditGame(Action action)
{
    const auto* game = action == Action::Add ? nullptr : Current();
    if (!game && action != Action::Add)
    {
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(action == Action::Add    ? Ui("添加作品", "Add game", "作品追加")
                          : action == Action::Edit ? Ui("编辑作品", "Edit game", "作品編集")
                                                   : Ui("关联程序", "Link program", "プログラム登録"));
    dialog.setMinimumWidth(460);
    auto* form = new QFormLayout(&dialog);
    form->setContentsMargins(24, 24, 24, 24);
    form->setSpacing(16);
    auto* title = new QLineEdit;
    title->setPlaceholderText(Ui("作品标题", "Game title", "作品タイトル"));
    if (game)
    {
        title->setText(QString::fromStdString(game->title));
        title->setReadOnly(action == Action::Install);
    }
    form->addRow(Ui("标题", "Title", "タイトル"), title);

    QComboBox status;
    QComboBox edition;
    QLineEdit program;
    if (action == Action::Edit)
    {
        AddStatuses(status);
        status.setCurrentIndex(status.findData(QString::fromStdString(game->status)));
        form->addRow(Ui("状态", "Status", "状態"), &status);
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
            edition.setEditText(Ui("默认版", "Default", "通常版"));
        }
        form->addRow(Ui("版本", "Edition", "バージョン"), &edition);
        program.setPlaceholderText(
            game ? Ui("选择已安装的 .exe 文件", "Choose an installed .exe", "インストールした .exe を選択")
                 : Ui("可选，稍后也能关联", "Optional. You can link it later.", "任意。後で登録できます。"));
        auto* choose = new QPushButton(Ui("浏览…", "Browse…", "参照…"));
        choose->setAutoDefault(false);
        auto* row = new QHBoxLayout;
        row->addWidget(&program);
        row->addWidget(choose);
        form->addRow(Ui("程序", "Program", "プログラム"), row);
        connect(choose, &QPushButton::clicked, &dialog,
                [&]()
                {
                    const auto path = QFileDialog::getOpenFileName(
                        &dialog, Ui("选择游戏程序", "Choose game program", "ゲームプログラムの選択"),
                        program.text(), Ui("应用程序 (*.exe)", "Applications (*.exe)", "アプリ (*.exe)"));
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
    buttons->addButton(Ui("取消", "Cancel", "キャンセル"), QDialogButtonBox::RejectRole);
    auto* save = buttons->addButton(Ui("保存", "Save", "保存"), QDialogButtonBox::AcceptRole);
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
                if (action == Action::Edit && game->status != "completed" &&
                    status.currentData() == "completed" &&
                    QMessageBox::question(&dialog, "AtriBox",
                                          Ui("确认标记作品已通关？", "Mark this game as completed?",
                                             "クリア済みにしますか？")) != QMessageBox::Yes)
                {
                    return;
                }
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
    QMessageBox dialog(QMessageBox::Question, Ui("移出游戏库", "Remove from library", "ライブラリから外す"),
                       Ui("将「", "Remove 「", "「") + QString::fromStdString(target.title) +
                           Ui("」移出游戏库？", "」 from the library?", "」をライブラリから外しますか？"),
                       QMessageBox::NoButton, this);
    dialog.setTextFormat(Qt::PlainText);
    dialog.setInformativeText(Ui("将解除该作品的所有安装关联，保留游戏文件和存档。\n\n",
                                 "The installations will be unlinked. Files and saves will be kept.\n\n",
                                 "登録を解除します。ゲームとセーブは保持されます。\n\n") +
                              QString::fromStdString(target.id));
    dialog.setDefaultButton(dialog.addButton(Ui("取消", "Cancel", "キャンセル"), QMessageBox::RejectRole));
    const auto* remove = dialog.addButton(Ui("移出", "Remove", "外す"), QMessageBox::DestructiveRole);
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
