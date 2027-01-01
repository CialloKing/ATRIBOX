#include "components/widgets.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "save_rules.hpp"
#include "sync.hpp"
#include "ui.hpp"

#include <QAction>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
using namespace atri;
using Field = BatchChange::Field;
enum Action
{
    ChangeStatus,
    Join,
    Leave,
    Tag,
    Untag,
    SyncOptions,
    BackupOptions
};

QString Value(const std::string& value)
{
    if (value == "present")
    {
        return Ui("有", "Present", "あり");
    }
    if (value == "absent")
    {
        return Ui("无", "Absent", "なし");
    }
    return value.empty() ? QString("—") : QString(StatusFor(QString::fromStdString(value)).name);
}

// 预览只允许提交有变化的项，执行结果只允许勾选失败项重新预览。
bool ReviewRows(QWidget* parent, const QString& action, const EditRows& rows, bool preview,
                std::vector<EditTarget>& selected)
{
    QDialog dialog(parent);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(preview ? Ui("预览批量编辑", "Preview edits", "一括編集の確認")
                                  : Ui("批量编辑结果", "Edit results", "一括編集の結果"));
    dialog.resize(740, std::clamp(166 + 32 * int(rows.size()), 260, 540));
    QVBoxLayout layout(&dialog);
    QLabel summary;
    desktop::SetupMessage(summary);
    layout.addWidget(&summary);
    QTableWidget table(int(rows.size()), 4);
    table.setObjectName("editRows");
    table.setHorizontalHeaderLabels(QStringList()
                                    << Ui("作品", "Game", "作品") << Ui("原值", "Before", "変更前")
                                    << Ui("新值", "After", "変更後") << Ui("结果", "Result", "結果"));
    desktop::SetupTable(table);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table.horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    layout.addWidget(&table);
    int failed = 0;
    for (int i = 0; i < table.rowCount(); ++i)
    {
        const auto& row = rows[i];
        const auto id = QString::fromStdString(row.target.id);
        auto* title = new QTableWidgetItem(QString::fromStdString(row.title) + "  ·  " + id.left(8));
        title->setToolTip(id);
        table.setItem(i, 0, title);
        table.setItem(i, 1, new QTableWidgetItem(Value(row.before)));
        table.setItem(i, 2, new QTableWidgetItem(Value(row.after)));
        QString result;
        if (row.error)
        {
            ++failed;
            result = ErrorText(*row.error);
            if (!preview)
            {
                title->setCheckState(Qt::Checked);
            }
        }
        else if (row.before == row.after)
        {
            result = Ui("无变化", "Unchanged", "変更なし");
        }
        else
        {
            result = preview ? Ui("待确认", "Pending", "確認待ち") : Ui("已保存", "Saved", "保存済み");
            if (preview)
            {
                selected.push_back(row.target);
            }
        }
        table.setItem(i, 3, new QTableWidgetItem(result));
    }
    const bool retry = !preview || selected.empty();
    summary.setText(
        action + "   ·   " +
        (retry ? QString(Ui("共 %1 项，失败 %2 项", "%1 items, %2 failed", "%1 件中 %2 件失敗"))
                     .arg(rows.size())
                     .arg(failed)
               : QString(Ui("将修改 %1 / %2 部作品", "Changing %1 of %2 games", "%2 件中 %1 件を変更"))
                     .arg(selected.size())
                     .arg(rows.size())));
    QDialogButtonBox buttons;
    auto* close = buttons.addButton(preview ? QDialogButtonBox::Cancel : QDialogButtonBox::Close);
    close->setText(preview ? Ui("取消", "Cancel", "キャンセル") : Ui("关闭", "Close", "閉じる"));
    close->setDefault(true);
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    if (!retry || failed)
    {
        auto* apply = buttons.addButton(retry ? Ui("重新预览失败项", "Review failed edits", "失敗分を再確認")
                                              : Ui("确认修改", "Apply changes", "変更を適用"),
                                        QDialogButtonBox::AcceptRole);
        apply->setObjectName("applyBatch");
        QObject::connect(apply, &QPushButton::clicked, &dialog, &QDialog::accept);
    }
    layout.addWidget(&buttons);
    if (dialog.exec() != QDialog::Accepted)
    {
        selected.clear();
        return false;
    }
    if (retry)
    {
        for (int i = 0; i < table.rowCount(); ++i)
        {
            if (rows[i].error && (preview || table.item(i, 0)->checkState() == Qt::Checked))
            {
                selected.push_back(rows[i].target);
            }
        }
    }
    return !retry;
}
} // namespace

QWidget* LibraryWindow::BatchPanel()
{
    auto* panel = new QWidget;
    panel->setObjectName("panel");
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(22, 32, 22, 24);
    layout->setSpacing(14);
    selection_ = desktop::Label({}, desktop::TextRole::Heading);
    layout->addWidget(selection_);
    auto* hint = desktop::Caption(Ui("Ctrl 增减选择，Shift 连选，Ctrl+A 全选当前结果。",
                                     "Ctrl to toggle, Shift for a range, Ctrl+A for all results.",
                                     "Ctrl で追加・解除、Shift で範囲選択、Ctrl+A で結果を全選択。"));
    layout->addWidget(hint);
    batchAction_ = new QComboBox;
    batchAction_->setObjectName("batchAction");
    batchAction_->addItem(Ui("修改游玩状态", "Set status", "状態を変更"));
    batchAction_->addItem(Ui("加入分类或收藏夹", "Add to collection", "分類に追加"));
    batchAction_->addItem(Ui("移出分类或收藏夹", "Remove from collection", "分類から外す"));
    batchAction_->addItem(Ui("添加个人标签", "Add personal tag", "個人タグを追加"));
    batchAction_->addItem(Ui("移除个人标签", "Remove personal tag", "個人タグを削除"));
    batchAction_->addItem(Ui("修改同步策略", "Edit sync settings", "同期設定を変更"));
#ifdef Q_OS_WIN
    batchAction_->addItem(Ui("修改存档规则", "Edit save rules", "保存ルールを変更"));
#endif
    layout->addWidget(batchAction_);
    batchStatus_ = new QComboBox;
    AddStatuses(*batchStatus_);
    layout->addWidget(batchStatus_);
    batchCollection_ = new QComboBox;
    batchCollection_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    batchCollection_->hide();
    layout->addWidget(batchCollection_);
    batchTag_ = new QLineEdit;
    batchTag_->setPlaceholderText(Ui("输入一个个人标签", "Enter one tag", "タグを一つ入力"));
    batchTag_->hide();
    layout->addWidget(batchTag_);
    connect(batchAction_, &QComboBox::currentIndexChanged, this,
            [this](int index)
            {
                batchStatus_->setVisible(index == ChangeStatus);
                batchCollection_->setVisible(index == Join || index == Leave);
                batchTag_->setVisible(index == Tag || index == Untag);
            });
    auto* preview = desktop::Button(Ui("预览批量编辑…", "Preview edits…", "一括編集の確認…"), "primary",
                                    desktop::ButtonRole::Primary);
    preview->setProperty("command", "ui.batch");
    layout->addWidget(preview);
    connect(preview, &QPushButton::clicked, this, &LibraryWindow::EditBatch);
    auto* fill = desktop::Button(Ui("补全所选作品资料…", "Fill selected metadata…", "選択作品の資料補完…"));
    fill->setProperty("command", "ui.fillSelected");
    layout->addWidget(fill);
    connect(fill, &QPushButton::clicked, fillSelected_, &QAction::trigger);
    auto* sync = desktop::Button(Ui("同步所选作品…", "Sync selected…", "選択作品を同期…"), "syncSelected");
    layout->addWidget(sync);
    connect(sync, &QPushButton::clicked, this,
            [this]
            {
                OpenSync(true);
            });
    auto* clear = desktop::Button(Ui("取消多选", "Exit selection", "複数選択を解除"));
    layout->addWidget(clear);
    connect(clear, &QPushButton::clicked, this,
            [this]
            {
                items_->setCurrentRow(qMax(0, items_->currentRow()), QItemSelectionModel::ClearAndSelect);
                items_->setFocus(Qt::ShortcutFocusReason);
            });
    layout->addStretch();
    return panel;
}

void LibraryWindow::EditBatch()
{
    auto targets = items_->Selection();
    const auto action = batchAction_->currentIndex();
    if (action == SyncOptions)
    {
        std::vector<std::string> games;
        for (const auto& target : targets)
        {
            games.push_back(target.id);
        }
        EditSyncRoutes(*this, library_.File(), games);
        return;
    }
#ifdef Q_OS_WIN
    if (action == BackupOptions)
    {
        EditBackupOptions(*this, library_, targets);
        Refresh("", true);
        return;
    }
#endif
    BatchChange edit(Field::Status, batchStatus_->currentData().toString().toStdString());
    auto label = batchStatus_->currentText();
    if (action == Join || action == Leave)
    {
        edit = BatchChange(Field::Collection, batchCollection_->currentData().toString().toStdString(),
                           action == Join);
        label = batchCollection_->currentText();
    }
    else if (action == Tag || action == Untag)
    {
        label = batchTag_->text().trimmed();
        if (label.isEmpty())
        {
            batchTag_->setFocus();
            return;
        }
        edit = BatchChange(Field::Tag, label.toStdString(), action == Tag);
    }
    label = batchAction_->currentText() + "   ·   " + label;
    bool preview = true;
    bool changed = false;
    EditRows failures;
    while (!targets.empty())
    {
        const auto result = EditSelection(library_, targets, edit, preview);
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            break;
        }
        auto rows = std::get<EditRows>(result);
        if (!preview)
        {
            changed = true;
            // 初次预览中的冲突也可重试。只保留仍能访问的作品。
            for (const auto& row : failures)
            {
                if (std::holds_alternative<Game>(library_.Show(row.target.id)))
                {
                    rows.push_back(row);
                }
            }
        }
        failures.clear();
        targets.clear();
        const bool apply = ReviewRows(this, label, rows, preview, targets);
        if (apply)
        {
            for (const auto& row : rows)
            {
                if (row.error)
                {
                    failures.push_back(row);
                }
            }
        }
        preview = !apply;
    }
    if (changed)
    {
        Refresh();
    }
}
