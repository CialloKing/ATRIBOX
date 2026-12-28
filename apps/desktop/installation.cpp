#include "application/installation.hpp"
#include "application/sync.hpp"
#include "async.hpp"
#include "components/widgets.hpp"
#include "library_window.hpp"
#include "sync.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <algorithm>

using namespace atri;

namespace
{
using Json = nlohmann::json;

QString Reason(const Json& reason)
{
    if (reason == "save_root")
    {
        return Ui("存档", "Saves", "セーブ");
    }
    if (reason == "local_only")
    {
        return Ui("仅本机", "Local only", "ローカルのみ");
    }
    if (reason == "pattern")
    {
        return Ui("手动保留", "Keep", "保持");
    }
    return Ui("受保护", "Protected", "保護対象");
}

template <class Action> bool Review(QWidget& parent, const QString& title, bool uninstall, Action action)
{
    TaskDialog dialog(&parent);
    dialog.setObjectName("reviewGameFiles");
    dialog.setWindowTitle(title);
    dialog.resize(760, 580);
    QVBoxLayout layout(&dialog);
    QLabel summary;
    summary.setTextFormat(Qt::PlainText);
    summary.setWordWrap(true);
    summary.setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout.addWidget(&summary);
    QCheckBox prune(Ui("同时移除本机独有的未保护文件", "Also remove unprotected local-only files",
                       "この端末にしかない保護対象外のファイルも削除"));
    prune.setVisible(!uninstall);
    layout.addWidget(&prune);
    QLineEdit filter;
    filter.setPlaceholderText(Ui("筛选路径，不改变选择", "Filter paths without changing selection",
                                 "選択を変えずにパスで絞り込む"));
    layout.addWidget(&filter);
    QTreeWidget table;
    table.setHeaderLabels(QStringList() << Ui("保留", "Keep", "保持") << Ui("操作", "Action", "操作")
                                        << Ui("相对路径", "Relative path", "相対パス"));
    table.setRootIsDecorated(false);
    table.header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table.header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    layout.addWidget(&table, 1);
    QLabel status;
    status.setTextFormat(Qt::PlainText);
    status.setWordWrap(true);
    layout.addWidget(&status);
    QDialogButtonBox buttons(QDialogButtonBox::Cancel);
    auto* preview =
        buttons.addButton(Ui("重新预览", "Preview again", "再確認"), QDialogButtonBox::ActionRole);
    auto* apply = buttons.addButton(uninstall ? Ui("卸载本体…", "Uninstall…", "アンインストール…")
                                              : Ui("恢复本体…", "Restore…", "本体を復元…"),
                                    QDialogButtonBox::ActionRole);
    SetRole(*apply, uninstall ? desktop::ButtonRole::Destructive : desktop::ButtonRole::Primary);
    apply->setAutoDefault(false);
    apply->setObjectName("applyGameFiles");
    preview->setObjectName("previewGameFiles");
    layout.addWidget(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto display = [&]
    {
        for (int i = 0; i < table.topLevelItemCount(); ++i)
        {
            auto* item = table.topLevelItem(i);
            item->setHidden(!item->text(2).contains(filter.text(), Qt::CaseInsensitive));
        }
    };
    QObject::connect(&filter, &QLineEdit::textChanged, &dialog, display);
    auto changed = [&]
    {
        apply->setEnabled(false);
        status.setText(Ui("选择已变化，请重新预览全部差异。", "Selection changed. Preview all changes again.",
                          "選択が変わりました。すべての差分を再確認してください。"));
    };
    QObject::connect(&table, &QTreeWidget::itemChanged, &dialog, changed);
    QObject::connect(&prune, &QCheckBox::toggled, &dialog, changed);
    std::string token;
    auto run = [&](bool confirm)
    {
        std::vector<std::string> exclude;
        for (int i = 0; i < table.topLevelItemCount(); ++i)
        {
            const auto* item = table.topLevelItem(i);
            if (item->checkState(0) == Qt::Checked)
            {
                exclude.push_back(item->text(2).toStdString());
            }
        }
        // 复选项在重新预览后可能换到保留组。固定顺序，确保确认使用同一份选择。
        std::ranges::sort(exclude);
        dialog.setEnabled(false);
        apply->setEnabled(false);
        status.setText(confirm ? Ui("正在应用变更…", "Applying changes…", "変更を適用中…")
                               : Ui("正在校验文件…", "Verifying files…", "ファイルを検証中…"));
        RunAsync(
            dialog,
            [action, exclude, remove = prune.isChecked(), plan = confirm ? token : std::string()]
            {
                return action(exclude, remove, plan);
            },
            [&, confirm](Result<Json> result)
            {
                dialog.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status.setText(ErrorText(*error));
                    return;
                }
                const auto& data = std::get<Json>(result);
                if (confirm)
                {
                    if (data.contains("cleanup_pending"))
                    {
                        QMessageBox::warning(
                            &dialog, title,
                            QString(Ui("操作完成，请核对残留暂存目录 %1",
                                       "Done. Review the remaining staging folder %1",
                                       "完了しました。残った一時フォルダーを確認してください %1"))
                                .arg(QString::fromStdString(data.at("cleanup_pending"))));
                    }
                    dialog.accept();
                    return;
                }
                token = data.at(uninstall ? "plan" : "sync_state");
                const QSignalBlocker guard(table);
                table.clear();
                filter.clear();
                summary.setText(title + "\n" + QString::fromStdString(data.at("directory")));
                auto row = [&](const QString& operation, const std::string& path, bool editable, bool keep)
                {
                    auto* item = new QTreeWidgetItem(&table);
                    if (editable && data.at("program") != path)
                    {
                        item->setCheckState(0, keep ? Qt::Checked : Qt::Unchecked);
                    }
                    item->setText(1, operation);
                    item->setText(2, QString::fromStdString(path));
                    item->setToolTip(2, Qt::convertFromPlainText(item->text(2)));
                };
                for (const auto* key : {"remove", "replace", "add"})
                {
                    if (!data.contains(key))
                    {
                        continue;
                    }
                    const auto* label = std::string_view(key) == "remove"    ? Ui("移除", "Remove", "削除")
                                        : std::string_view(key) == "replace" ? Ui("替换", "Replace", "置換")
                                                                             : Ui("新增", "Add", "追加");
                    for (const auto& path : data.at(key))
                    {
                        row(label, path, true, false);
                    }
                }
                const auto changes = table.topLevelItemCount();
                for (const auto& [path, reason] : data.at("protected").items())
                {
                    row(Reason(reason), path, reason == "pattern", true);
                }
                apply->setEnabled(changes > 0);
                status.setText(
                    QString(Ui("共 %1 项变更。勾选要保留的文件后重新预览。存档和受保护项目不会改动。",
                               "%1 changes. Check files to keep, then preview again. Saves and protected "
                               "items stay intact.",
                               "変更 %1 "
                               "件。保持するファイルにチェックして再確認してください。セーブと保護項目は変更"
                               "しません。"))
                        .arg(changes));
            });
    };
    QObject::connect(preview, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         run(false);
                     });
    QObject::connect(
        apply, &QPushButton::clicked, &dialog,
        [&]
        {
            QMessageBox prompt(
                QMessageBox::Warning, title,
                uninstall
                    ? Ui("移除列出的本体文件并解除本机安装关联和配置？作品、历史和远端副本会保留。",
                         "Remove the listed files and local installation settings? Keep the game entry, "
                         "history and remote copies.",
                         "一覧の本体ファイルとこの端末の登録・設定を削除しますか？作品、履歴、リモートのデー"
                         "タは残ります。")
                    : Ui("按预览改写安装目录中的文件？请确认批次来源可信。",
                         "Apply all reviewed changes to the installation? Confirm you trust this batch.",
                         "確認した変更を適用しますか？信頼できるバッチか確認してください。"),
                QMessageBox::Yes | QMessageBox::Cancel, &dialog);
            SetRole(*prompt.button(QMessageBox::Yes),
                    uninstall ? desktop::ButtonRole::Destructive : desktop::ButtonRole::Primary);
            prompt.setDefaultButton(QMessageBox::Cancel);
            prompt.setTextFormat(Qt::PlainText);
            prompt.setInformativeText(summary.text());
            if (prompt.exec() == QMessageBox::Yes)
            {
                run(true);
            }
        });
    run(false);
    return dialog.exec() == QDialog::Accepted;
}
} // namespace

void LibraryWindow::UninstallProgram()
{
    if (!Current() || programs_->currentIndex() < 0)
    {
        return;
    }
    const auto game = *Current();
    const auto id = programs_->currentData().toString().toStdString();
    Review(*this,
           QString(Ui("本机卸载 · ", "Uninstall · ", "アンインストール · ")) +
               QString::fromStdString(game.title),
           true,
           [file = library_.File(), id, owner = game.id](const auto& exclude, bool,
                                                         const auto& token) -> Result<Json>
           {
               // 预览期间其他入口可能完成恢复。每次重读修订，确认仍须与原计划逐项一致。
               const Library library(file);
               const auto current = library.Show(owner);
               if (const auto* error = std::get_if<Error>(&current))
               {
                   return *error;
               }
               UninstallRequest request;
               request.game = owner;
               request.installation = id;
               request.revision = std::get<Game>(current).revision;
               request.exclude = exclude;
               request.plan = token;
               request.preview = token.empty();
               request.confirmed = !request.preview;
               return Uninstall(library, request);
           });
    Refresh(game.id);
}

bool RestoreInstallation(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                         const std::string& remote, const std::string& batch, const std::string& policy)
{
    const auto title = QString(Ui("恢复本体 · ", "Restore game files · ", "本体を復元 · ")) +
                       QString::fromStdString(remote + " · " + batch.substr(0, 12));
    return Review(parent, title, false,
                  [=](const auto& exclude, bool prune, const auto& token)
                  {
                      SyncRequest request;
                      request.remote = remote;
                      request.expectedPolicy = policy;
                      request.installation = installation;
                      request.gameBatch = batch;
                      request.restoreGame = true;
                      request.pruneGame = prune;
                      request.exclude = exclude;
                      request.preview = token.empty();
                      request.confirmed = !request.preview;
                      request.expectedState = token;
                      return Sync(file).Run(request);
                  });
}
