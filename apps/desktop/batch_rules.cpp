#include "async.hpp"
#include "components/widgets.hpp"
#include "save_rules.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>
#include <map>

namespace
{
using namespace atri;
using Json = Saves::Json;

struct RuleRow
{
    std::string game, title, installation, executable;
    std::int64_t revision = 0;
    Json rules, before, preview;
    std::optional<Error> error;
    bool selected = false;
};

using Rows = std::vector<RuleRow>;

void PreviewRule(const Saves& saves, RuleRow& row, const std::string& key, const Json& value)
{
    auto current = saves.Rules(row.installation);
    if (const auto* error = std::get_if<Error>(&current))
    {
        row.error = *error;
        return;
    }
    const auto& info = std::get<Json>(current);
    row.rules = info.at("rules");
    if (row.rules.is_null())
    {
        return;
    }
    // 只更新选中的备份设置，保留各实例自己的根、排除项和兼容版本授权。
    row.before = row.rules.at(key);
    row.rules[key] = value;
    auto plan = saves.Configure(row.installation, row.rules, row.revision, true, false);
    if (const auto* error = std::get_if<Error>(&plan))
    {
        row.error = *error;
        return;
    }
    row.preview = std::get<Json>(std::move(plan));
    row.selected = row.before != value;
}

Rows Preview(const Library& library, const std::vector<EditTarget>& targets, const std::string& key,
             const Json& value)
{
    Rows rows;
    Saves saves(library.File());
    for (const auto& target : targets)
    {
        const auto result = library.Show(target.id);
        if (const auto* error = std::get_if<Error>(&result))
        {
            if (error->code != "GAME_NOT_FOUND")
            {
                auto& row = rows.emplace_back();
                row.title = target.id;
                row.error = *error;
            }
            continue;
        }
        const auto& game = std::get<Game>(result);
        const auto start = rows.size();
        for (const auto& edition : game.editions)
        {
            for (const auto& instance : edition.installations)
            {
                auto& row = rows.emplace_back();
                row.game = game.id;
                row.title = game.title + "  ·  " + edition.name;
                row.installation = instance.id;
                row.executable = instance.executable;
                row.revision = game.revision;
                PreviewRule(saves, row, key, value);
            }
        }
        if (start == rows.size())
        {
            rows.emplace_back().title = game.title + "  ·  " + game.id.substr(0, 8);
        }
    }
    return rows;
}

Rows Apply(const Saves& saves, Rows rows)
{
    // 同一作品的安装实例共用修订。只沿用本次成功写回的修订，其他入口的编辑仍会产生冲突。
    std::map<std::string, std::int64_t> revisions;
    for (auto& row : rows)
    {
        if (!row.selected)
        {
            continue;
        }
        auto& revision = revisions.try_emplace(row.game, row.revision).first->second;
        const auto saved = saves.Configure(row.installation, row.rules, revision, false, true);
        if (const auto* error = std::get_if<Error>(&saved))
        {
            row.error = *error;
            continue;
        }
        revision = std::get<Json>(saved).at("revision");
    }
    return rows;
}

QString Value(const Json& value)
{
    if (value.is_boolean())
    {
        return value.get<bool>() ? Ui("开启", "On", "オン") : Ui("关闭", "Off", "オフ");
    }
    return QString::number(value.get<int>());
}
} // namespace

void EditBackupOptions(QWidget& parent, const atri::Library& library,
                       const std::vector<atri::EditTarget>& targets)
{
    TaskDialog dialog(&parent);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("批量编辑存档规则", "Edit save rules", "保存ルールの一括編集"));
    dialog.resize(950, 510);
    QVBoxLayout layout(&dialog);
    QLabel hint(Ui("只修改已确认规则中的一项设置。存档位置、排除项和兼容版本保持不变。",
                   "Change one setting in confirmed rules. Locations, exclusions and compatible editions "
                   "stay unchanged.",
                   "確認済みルールの設定を一つ変更します。保存場所、除外項目、互換版は維持されます。"));
    desktop::SetupMessage(hint, desktop::TextRole::Caption);
    layout.addWidget(&hint);
    QHBoxLayout options;
    QComboBox field, toggle;
    QSpinBox number;
    field.setObjectName("backupField");
    toggle.setObjectName("backupSwitch");
    number.setObjectName("backupNumber");
    field.addItem(Ui("退出后备份", "Back up on exit", "終了時に保存"), "auto_exit");
    field.addItem(Ui("存档变更时备份", "Back up on change", "変更時に保存"), "on_change");
    field.addItem(Ui("快捷键 Ctrl+Alt+F8", "Hotkey Ctrl+Alt+F8", "キー Ctrl+Alt+F8"), "hotkey");
    field.addItem(Ui("运行中定时备份（分钟）", "Backup interval (min)", "定期保存（分）"),
                  "interval_minutes");
    field.addItem(Ui("保留自动快照（份）", "Auto snapshots to keep", "自動保存の保持数"), "keep");
    toggle.addItem(Ui("开启", "On", "オン"), true);
    toggle.addItem(Ui("关闭", "Off", "オフ"), false);
    number.hide();
    QPushButton preview(Ui("预览差异", "Preview changes", "変更を確認"));
    preview.setObjectName("previewRules");
    options.addWidget(&field);
    options.addWidget(&toggle);
    options.addWidget(&number);
    options.addWidget(&preview);
    options.addStretch();
    layout.addLayout(&options);
    QTableWidget table(0, 4);
    table.setObjectName("backupRows");
    table.setHorizontalHeaderLabels(QStringList()
                                    << Ui("作品与安装实例", "Game and installation", "作品とインストール")
                                    << Ui("原值", "Before", "変更前") << Ui("新值", "After", "変更後")
                                    << Ui("结果", "Result", "結果"));
    table.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table.horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSelectionMode(QAbstractItemView::SingleSelection);
    layout.addWidget(&table);
    QPlainTextEdit details;
    details.setReadOnly(true);
    details.setMaximumHeight(105);
    layout.addWidget(&details);
    QHBoxLayout buttons;
    QPushButton apply(Ui("确认修改勾选项", "Apply checked changes", "選択した変更を適用")),
        close(Ui("关闭", "Close", "閉じる"));
    apply.setObjectName("applyRules");
    apply.setEnabled(false);
    close.setDefault(true);
    apply.setAutoDefault(false);
    QObject::connect(&table, &QTableWidget::itemChanged, &dialog,
                     [&]
                     {
                         for (int i = 0; i < table.rowCount(); ++i)
                         {
                             if (table.item(i, 0)->checkState() == Qt::Checked)
                             {
                                 apply.setEnabled(true);
                                 return;
                             }
                         }
                         apply.setEnabled(false);
                     });
    buttons.addStretch();
    buttons.addWidget(&apply);
    buttons.addWidget(&close);
    layout.addLayout(&buttons);

    Rows rows;
    auto invalidate = [&]
    {
        rows.clear();
        table.setRowCount(0);
        details.clear();
        apply.setEnabled(false);
    };
    QObject::connect(&field, &QComboBox::currentIndexChanged, &dialog,
                     [&]
                     {
                         const bool keep = field.currentData() == "keep";
                         const bool numeric = keep || field.currentData() == "interval_minutes";
                         toggle.setVisible(!numeric);
                         number.setVisible(numeric);
                         number.setRange(keep ? 1 : 0, keep ? 10000 : 1440);
                         number.setSpecialValueText(keep ? QString() : Ui("关闭", "Off", "オフ"));
                         number.setValue(keep ? 30 : 0);
                         invalidate();
                     });
    QObject::connect(&toggle, &QComboBox::currentIndexChanged, &dialog, invalidate);
    QObject::connect(&number, &QSpinBox::valueChanged, &dialog, invalidate);
    QObject::connect(&table, &QTableWidget::currentCellChanged, &dialog,
                     [&](int i)
                     {
                         details.setPlainText(i < 0 ? QString()
                                                    : table.item(i, 0)->data(Qt::UserRole).toString());
                     });
    const auto display = [&](Rows result, bool saved)
    {
        invalidate();
        rows = std::move(result);
        QSignalBlocker blocker(table);
        table.setRowCount(int(rows.size()));
        for (int i = 0; i < table.rowCount(); ++i)
        {
            const auto& row = rows[i];
            auto* title = new QTableWidgetItem(QString::fromStdString(
                row.installation.empty() ? row.title : row.title + "  ·  " + row.installation.substr(0, 8)));
            QStringList info;
            info << QString::fromStdString(row.executable);
            QString status;
            if (row.error)
            {
                status = ErrorText(*row.error);
            }
            else if (row.preview.is_null())
            {
                status = row.installation.empty() ? Ui("未安装", "Not installed", "未インストール")
                                                  : Ui("未确认规则", "No confirmed rules", "ルール未設定");
            }
            else
            {
                info << SaveLocations(row.preview);
                const auto& after = row.rules.at(field.currentData().toString().toStdString());
                table.setItem(i, 1, new QTableWidgetItem(Value(row.before)));
                table.setItem(i, 2, new QTableWidgetItem(Value(after)));
                status = row.before == after ? Ui("无变化", "Unchanged", "変更なし")
                         : !row.selected     ? Ui("已跳过", "Skipped", "スキップ")
                         : saved             ? Ui("已保存", "Saved", "保存済み")
                                             : Ui("待确认", "Pending", "確認待ち");
                if (row.selected && !saved)
                {
                    title->setCheckState(Qt::Checked);
                    apply.setEnabled(true);
                    const auto& expired = row.preview.at("expire_after_next");
                    if (!expired.empty())
                    {
                        status +=
                            QString(Ui(" · 下次自动备份预计淘汰 %1 份", " · %1 expire on next auto backup",
                                       " · 次回自動保存で %1 件期限切れ"))
                                .arg(expired.size());
                        for (const auto& id : expired)
                        {
                            info << QString::fromStdString(id.get<std::string>());
                        }
                    }
                }
            }
            title->setData(Qt::UserRole, info.join("\n"));
            table.setItem(i, 0, title);
            table.setItem(i, 3, new QTableWidgetItem(status));
        }
        if (table.rowCount())
        {
            blocker.unblock();
            table.setCurrentCell(0, 0);
        }
        dialog.setEnabled(true);
        if (rows.empty())
        {
            details.setPlainText(Ui("没有可编辑的作品", "No games to edit", "編集可能な作品がありません"));
        }
    };
    QObject::connect(&preview, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto key = field.currentData().toString().toStdString();
                         const auto value =
                             number.isVisible() ? Json(number.value()) : Json(toggle.currentData().toBool());
                         dialog.setEnabled(false);
                         details.setPlainText(
                             Ui("正在处理存档规则…", "Processing save rules…", "保存ルールを処理中…"));
                         RunAsync(
                             dialog,
                             [library, targets, key, value]
                             {
                                 return Preview(library, targets, key, value);
                             },
                             [&](Rows result)
                             {
                                 display(std::move(result), false);
                             });
                     });
    QObject::connect(
        &apply, &QPushButton::clicked, &dialog,
        [&]
        {
            for (int i = 0; i < table.rowCount(); ++i)
            {
                rows[i].selected = rows[i].selected && table.item(i, 0)->checkState() == Qt::Checked;
            }
            dialog.setEnabled(false);
            details.setPlainText(Ui("正在处理存档规则…", "Processing save rules…", "保存ルールを処理中…"));
            RunAsync(
                dialog,
                [saves = Saves(library.File()), selected = std::move(rows)]() mutable
                {
                    return Apply(saves, std::move(selected));
                },
                [&](Rows result)
                {
                    display(std::move(result), true);
                });
        });
    QObject::connect(&close, &QPushButton::clicked, &dialog, &QDialog::reject);
    dialog.exec();
}
