#include "application/backups.hpp"
#include "async.hpp"
#include "library_window.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QDateTime>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QVBoxLayout>

void ManageBackups(QWidget* parent, const std::filesystem::path& file, const atri::Error* failure)
{
    using namespace atri;
    const DatabaseBackups backups(file);
    TaskDialog dialog(parent);
    dialog.setWindowTitle(Ui("数据库备份与恢复", "Database backups", "データベースの復元"));
    dialog.resize(560, 360);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(22, 22, 22, 22);
    if (failure)
    {
        auto* notice =
            new QLabel(QString(Ui("只读恢复模式 · %1\n无法打开档案，原库和日志将保留。",
                                  "Read-only recovery · %1\nThe original database and logs will be kept.",
                                  "読み取り専用モード · %1\n元のデータベースとログは保持されます。"))
                           .arg(QString::fromStdString(failure->code)));
        layout->addWidget(notice);
    }
    auto* detail =
        new QLabel(Ui("数据库副本包含隐私记录。截图、封面和存档对象需另行保存。恢复时会从原档案尝试补回。",
                      "Backups contain hidden records. Keep separate copies of screenshots, covers and save "
                      "objects. Recovery will look for them in the original profile.",
                      "非表示の記録も含まれます。画像とセーブデータは別途保管してください。復元時に元の場所か"
                      "らコピーします。"));
    detail->setWordWrap(true);
    layout->addWidget(detail);
    QListWidget list;
    layout->addWidget(&list);
    auto* actions = new QHBoxLayout;
    layout->addLayout(actions);
    QPushButton create(Ui("手动备份", "Back up now", "今すぐバックアップ"));
    QPushButton restore(Ui("恢复到新档案…", "Restore to new profile…", "新規プロファイルに復元…"));
    QPushButton close(Ui("关闭", "Close", "閉じる"));
    actions->addWidget(&create);
    create.setVisible(!failure);
    actions->addStretch();
    actions->addWidget(&restore);
    actions->addWidget(&close);
    QObject::connect(&close, &QPushButton::clicked, &dialog, &QDialog::reject);
    auto refresh = [&]
    {
        list.clear();
        const auto entries = backups.List();
        restore.setEnabled(false);
        if (const auto* error = std::get_if<Error>(&entries))
        {
            list.addItem(QString::fromStdString(error->message));
            return;
        }
        for (const auto& entry : std::get<DatabaseBackups::Json>(entries))
        {
            const auto when = QDateTime::fromMSecsSinceEpoch(entry.at("created_ms").get<qint64>());
            const auto& kind = entry.at("kind");
            const auto label = kind == "daily"     ? Ui("每日", "Daily", "日次")
                               : kind == "weekly"  ? Ui("每周", "Weekly", "週次")
                               : kind == "upgrade" ? Ui("升级前", "Before upgrade", "更新前")
                                                   : Ui("手动保留", "Manual", "手動");
            auto* item =
                new QListWidgetItem(QString("%1     %2     %3")
                                        .arg(when.toString("yyyy-MM-dd  HH:mm:ss"), label,
                                             QLocale().formattedDataSize(entry.at("bytes").get<qint64>())),
                                    &list);
            item->setData(Qt::UserRole, QString::fromStdString(entry.at("id")));
        }
        if (!list.count())
        {
            list.addItem(Ui("暂无数据库备份", "No database backups", "バックアップはありません"));
            return;
        }
        list.setCurrentRow(0);
        restore.setEnabled(true);
    };
    auto finish = [&](const Result<DatabaseBackups::Json>& result)
    {
        dialog.setEnabled(true);
        if (const auto* error = std::get_if<Error>(&result))
        {
            QMessageBox::warning(&dialog, "AtriBox", QString::fromStdString(error->message));
            return;
        }
        const auto& data = std::get<DatabaseBackups::Json>(result);
        if (!data.contains("directory"))
        {
            refresh();
            return;
        }
        const auto path = QString::fromStdString(data.at("directory"));
        const auto text =
            QString(Ui("已恢复到 %1\n缺少的文件数为 %2。现在打开新档案？",
                       "Restored to %1\nMissing files: %2. Open the new profile?",
                       "%1 に復元しました。\n不足ファイル数 %2。新しいプロファイルを開きますか？"))
                .arg(path)
                .arg(data.at("missing_assets").get<qint64>());
        if (QMessageBox::question(&dialog, "AtriBox", text) == QMessageBox::Yes)
        {
            QStringList args;
            args << "--data-dir" << path;
            if (QProcess::startDetached(QApplication::applicationFilePath(), args))
            {
                dialog.accept();
            }
            else
            {
                QMessageBox::warning(&dialog, "AtriBox",
                                     Ui("启动失败", "Could not start AtriBox", "起動に失敗しました"));
            }
        }
    };
    QObject::connect(&create, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         dialog.setEnabled(false);
                         RunAsync(
                             dialog,
                             [backups]
                             {
                                 return backups.Create();
                             },
                             finish);
                     });
    QObject::connect(
        &restore, &QPushButton::clicked, &dialog,
        [&]
        {
            const auto id = list.currentItem()->data(Qt::UserRole).toString().toStdString();
            const auto root = QFileDialog::getExistingDirectory(
                &dialog, Ui("选择新档案的父目录", "Choose parent folder", "親フォルダーを選択"));
            if (root.isEmpty())
            {
                return;
            }
            const auto path =
                QDir(root).filePath("AtriBox-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"));
            const auto prompt =
                QString(Ui("将创建 %1\n隐私状态回到备份时点，助手和隐私同步授权将撤销。继续？",
                           "Create %1?\nVisibility returns to the backup date. Assistant and private sync "
                           "permissions will be revoked.",
                           "%1 "
                           "を作成します。表示状態は以前の設定に戻り、アシスタントと非公開同期の権限は失効し"
                           "ます。続行しますか？"))
                    .arg(path);
            if (QMessageBox::question(&dialog, "AtriBox", prompt, QMessageBox::Yes | QMessageBox::Cancel,
                                      QMessageBox::Cancel) == QMessageBox::Yes)
            {
                dialog.setEnabled(false);
                RunAsync(
                    dialog,
                    [backups, id, path]
                    {
                        return backups.Restore(id, path.toStdWString(), false, true);
                    },
                    finish);
            }
        });
    refresh();
    dialog.exec();
}
