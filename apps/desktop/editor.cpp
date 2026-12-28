#include "components/widgets.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "path_dialog.hpp"
#include "program.hpp"
#include "ui.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFormLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QUrl>

using namespace atri;

namespace
{
bool ConfirmStatus(QWidget* parent, const Game& game, const QString& status)
{
    return game.status == "completed" || status != "completed" ||
           QMessageBox::question(
               parent, brandName,
               Ui("确认标记作品已通关？", "Mark this game as completed?", "クリア済みにしますか？"),
               QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}
} // namespace

void LibraryWindow::ShowPlayStatus()
{
    const auto* game = Current();
    if (!game)
    {
        return;
    }
    const auto status = QString::fromStdString(game->status);
    for (auto* button : playStatus_->buttons())
    {
        if (button->objectName() == status)
        {
            button->setChecked(true);
            return;
        }
    }
}

void LibraryWindow::ChangePlayStatus(const QString& value)
{
    const auto* current = Current();
    const auto status = value.toStdString();
    if (!current || current->status == status)
    {
        return;
    }
    const auto game = *current;
    if (!ConfirmStatus(this, game, value))
    {
        ShowPlayStatus();
        return;
    }
    GameChanges changes;
    changes.expected_revision = game.revision;
    changes.status = status;
    const auto result = library_.Update(game.id, changes);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
    }
    Refresh(game.id);
}

void LibraryWindow::OpenGameFolder()
{
    const auto* game = Current();
    if (!game || programs_->currentData().toString().isEmpty())
    {
        return;
    }
    if (std::holds_alternative<Error>(library_.Show(game->id, game->revision)))
    {
        Refresh();
        return;
    }
    // 这里只能打开安装实例所在的现有目录，不能把登记的程序或 URL 交给系统执行。
    const auto folder = QFileInfo(programs_->currentData(Qt::ToolTipRole).toString()).absoluteDir();
    if (!folder.exists() || !QDesktopServices::openUrl(QUrl::fromLocalFile(folder.absolutePath())))
    {
        QMessageBox::warning(this, brandName,
                             Ui("无法打开游戏目录，请检查安装路径。",
                                "Cannot open the game folder. Check the installation path.",
                                "ゲームフォルダーを開けません。パスを確認してください。"));
    }
}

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
    const auto file =
        QFileDialog::getOpenFileName(this, Ui("选择移动后的程序", "Locate program", "移動先のプログラム"),
                                     QString(), InstallationFilter());
    if (file.isEmpty())
    {
        return;
    }
    const auto proposed =
        library_.Relocate(game.id, installation, FilePath(file), game.revision, true, false);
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
            library_.Relocate(game.id, installation, FilePath(file), game.revision, false, true);
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
        }
        Refresh(game.id);
    }
}

void LibraryWindow::UnlinkProgram()
{
    const auto installation = programs_->currentData().toString().toStdString();
    if (!Current() || installation.empty())
    {
        return;
    }
    const auto game = *Current();
    const auto preview = library_.Unlink(game.id, installation, game.revision, true, false);
    if (const auto* error = std::get_if<Error>(&preview))
    {
        Report(*error);
        Refresh(game.id);
        return;
    }
    const auto& change = std::get<UnlinkResult>(preview);
    QMessageBox prompt(
        QMessageBox::Question, Ui("解绑程序", "Unlink program", "プログラムの登録解除"),
        Ui("仅解除这项安装关联？", "Unlink just this installation?", "この登録だけを解除しますか？"),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    prompt.setDefaultButton(QMessageBox::Cancel);
    prompt.setTextFormat(Qt::PlainText);
    const auto impact =
        QString(Ui("将移除启动方案 %1 项、跟踪程序 %2 项和存档规则 %3 "
                   "项。\n保留游戏文件、版本、会话、快照和同步待办。",
                   "Remove %1 launch presets, %2 tracked programs and %3 save rules.\nGame files, editions, "
                   "sessions, snapshots and sync tasks will be kept.",
                   "起動設定 %1 件、追跡プログラム %2 件、セーブ規則 %3 "
                   "件を削除します。\nゲーム、版、履歴、スナップショットと同期タスクは保持します。"))
            .arg(change.presets)
            .arg(change.tracked_programs)
            .arg(change.rule_revision > 0 ? 1 : 0);
    prompt.setInformativeText(QString::fromStdString(game.title) + " · " + programs_->currentText() + "\n" +
                              programs_->currentData(Qt::ToolTipRole).toString() + "\n" +
                              QString::fromStdString(installation) + "\n\n" + impact);
    if (prompt.exec() != QMessageBox::Yes)
    {
        return;
    }
    const auto result = library_.Unlink(game.id, installation, game.revision, false, true);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
    }
    else
    {
        RememberProgram(game.id, change.edition_id);
    }
    Refresh(game.id);
}

void LibraryWindow::EditGame(Action action, const QString& initialPath)
{
    if (!Current())
    {
        return;
    }
    // 模态窗口期间后台刷新可能替换列表中的作品，提交须沿用打开时的修订。
    const auto game = *Current();
    PathDialog dialog(this);
    dialog.setWindowTitle(action == Action::Edit ? Ui("编辑作品", "Edit game", "作品編集")
                                                 : Ui("关联程序", "Link program", "プログラム登録"));
    dialog.setMinimumWidth(460);
    auto* form = new QFormLayout(&dialog);
    form->setContentsMargins(24, 24, 24, 24);
    form->setSpacing(16);
    auto* title = new QLineEdit;
    title->setPlaceholderText(Ui("作品标题", "Game title", "作品タイトル"));
    title->setText(QString::fromStdString(game.title));
    title->setReadOnly(action == Action::Install);
    form->addRow(Ui("标题", "Title", "タイトル"), title);

    QComboBox status;
    QComboBox edition;
    auto& program = dialog.path;
    if (action == Action::Edit)
    {
        AddStatuses(status);
        status.setCurrentIndex(status.findData(QString::fromStdString(game.status)));
        form->addRow(Ui("状态", "Status", "状態"), &status);
    }
    else
    {
        edition.setEditable(true);
        edition.setObjectName("linkEdition");
        edition.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        for (const auto& version : game.editions)
        {
            edition.addItem(QString::fromStdString(version.name), QString::fromStdString(version.id));
        }
        edition.setCurrentIndex(qMax(0, edition.findData(programs_->currentData(editionRole))));
        form->addRow(Ui("版本", "Edition", "バージョン"), &edition);
        program.setObjectName("linkProgram");
        program.setText(QDir::toNativeSeparators(initialPath));
        program.setPlaceholderText(Ui("选择或拖入游戏程序", "Choose or drop a game executable",
                                      "ゲームプログラムを選択またはドロップ"));
        auto* choose = new QPushButton(Ui("浏览…", "Browse…", "参照…"));
        choose->setAutoDefault(false);
        auto* row = new QHBoxLayout;
        row->addWidget(&program);
        row->addWidget(choose);
        form->addRow(Ui("程序", "Program", "プログラム"), row);
        dialog.EnablePathDrops(CanLinkProgram);
        connect(choose, &QPushButton::clicked, &dialog,
                [&]()
                {
                    const auto path = QFileDialog::getOpenFileName(
                        &dialog, Ui("选择游戏程序", "Choose game program", "ゲームプログラムの選択"),
                        program.text(), InstallationFilter());
                    if (!path.isEmpty())
                    {
                        program.setText(QDir::toNativeSeparators(path));
                    }
                });
    }
    auto* buttons = new QDialogButtonBox;
    buttons->addButton(Ui("取消", "Cancel", "キャンセル"), QDialogButtonBox::RejectRole);
    auto* save = buttons->addButton(Ui("保存", "Save", "保存"), QDialogButtonBox::AcceptRole);
    save->setObjectName("primary");
    SetRole(*save, desktop::ButtonRole::Primary);
    save->setDefault(true);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto submit = [&]() -> Result<Game>
    {
        const auto name = title->text().trimmed().toStdString();
        const auto version = edition.currentText().trimmed().toStdString();
        const auto path = FilePath(program.text().trimmed());
        if (action == Action::Install)
        {
            return library_.Install(game.id, version, path, game.revision);
        }
        GameChanges changes;
        changes.expected_revision = game.revision;
        changes.title = name;
        // 仅改标题时保留原始收藏状态，不能用界面显示的分组覆盖它。
        const auto selected = status.currentData().toString().toStdString();
        if (selected != game.status)
        {
            changes.status = selected;
        }
        return library_.Update(game.id, changes);
    };

    std::string savedId;
    connect(buttons, &QDialogButtonBox::accepted, &dialog,
            [&]()
            {
                if (action == Action::Edit && !ConfirmStatus(&dialog, game, status.currentData().toString()))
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
                const auto& updated = std::get<Game>(result);
                savedId = updated.id;
                if (action == Action::Install)
                {
                    for (const auto& version : updated.editions)
                    {
                        for (const auto& item : version.installations)
                        {
                            if (programs_->findData(QString::fromStdString(item.id)) < 0)
                            {
                                RememberProgram(savedId, item.id);
                            }
                        }
                    }
                }
                dialog.accept();
            });
    dialog.exec();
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
    dialog.setInformativeText(
        Ui("将解除本机安装关联，保留游戏文件、存档、会话、快照及远端副本。"
           "下次全库接收游戏时间时，远端仍有的作品会恢复入库。\n\n",
           "Unlink local installations. Keep game files, saves, sessions, snapshots and remote copies. "
           "A full playtime download will restore this game if it is still on the target.\n\n",
           "この端末の登録を解除します。ゲーム、セーブ、履歴、スナップショット、同期先のコピーは保持されます"
           "。"
           "同期先に残る作品は、全作品のプレイ時間を受信すると再登録されます。\n\n") +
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
