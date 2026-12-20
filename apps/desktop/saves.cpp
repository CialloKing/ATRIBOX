#include "library_window.hpp"

#include "async.hpp"
#include "history.hpp"
#include "save_rules.hpp"
#include "sync.hpp"
#include "task_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace atri;

namespace
{
using Json = Saves::Json;

QString Text(const Json& item, const char* key)
{
    return QString::fromStdString(item.at(key).get<std::string>());
}

QString Summary(const Json& info)
{
    const auto& rules = info.at("rules");
    if (rules.is_null())
    {
        return "请先确认存档位置，再创建第一份快照。";
    }
    const auto state = info.value("last_result", "");
    QStringList labels;
    labels << QString("%1 个位置").arg(info.at("resolved").size());
    if (rules.at("auto_exit"))
    {
        labels << "退出后备份";
    }
    if (info.at("steam_backup_only"))
    {
        labels << "Steam 默认仅备份";
    }
    if (info.at("activity") == "pending")
    {
        labels << "等待写入稳定";
    }
    else if (!state.empty())
    {
        labels << (state == "saved"       ? "自动备份已完成"
                   : state == "unchanged" ? "存档未变"
                                          : "自动备份 · " + QString::fromStdString(state));
    }
    return labels.join("    ·    ");
}

bool Difference(QWidget& parent, const Json& result, const QString& action)
{
    const bool restore = !action.isEmpty();
    const auto& changes = restore ? result.at("changes") : result;
    QDialog dialog(&parent);
    dialog.setWindowTitle(restore ? "核对恢复计划" : "与本机进度比较");
    dialog.resize(670, 420);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 18, 18, 18);
    QLabel summary(QString("%1 项变化").arg(changes.size()));
    summary.setObjectName("title");
    layout->addWidget(&summary);
    QPlainTextEdit details;
    details.setReadOnly(true);
    QStringList lines;
    if (restore)
    {
        lines << SaveLocations(result) << "";
    }
    for (const auto& change : changes)
    {
        const auto& op = change.at("action");
        const QString type = op == "create" ? "新增" : op == "remove" ? "移除" : "替换";
        lines << type + "    " + Text(change, "path");
    }
    details.setPlainText(changes.empty() ? "内容一致，无需替换。" : lines.join("\n"));
    layout->addWidget(&details);
    const bool steam = restore && result.at("steam_backup_only") && result.at("recovery") == "";
    QCheckBox cloud("已核对 Steam Cloud 状态，允许覆盖本机存档");
    if (steam)
    {
        layout->addWidget(&cloud);
    }
    auto* bar = new QHBoxLayout;
    bar->addStretch();
    QPushButton cancel(restore ? "取消" : "关闭"), ok(action);
    bar->addWidget(&cancel);
    if (restore)
    {
        bar->addWidget(&ok);
        ok.setEnabled(!steam);
        QObject::connect(&cloud, &QCheckBox::toggled, &ok, &QPushButton::setEnabled);
        QObject::connect(&ok, &QPushButton::clicked, &dialog, &QDialog::accept);
    }
    cancel.setDefault(true);
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    layout->addLayout(bar);
    return dialog.exec() == QDialog::Accepted;
}

Json EditDetails(QWidget& parent, const Json& row)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle("快照信息");
    dialog.resize(450, 290);
    auto* layout = new QFormLayout(&dialog);
    QLineEdit name(Text(row, "name"));
    QPlainTextEdit note(Text(row, "note"));
    QCheckBox locked("锁定，自动清理时保留");
    locked.setChecked(row.at("locked"));
    layout->addRow("名称", &name);
    layout->addRow("备注", &note);
    layout->addRow(&locked);
    QPushButton submit("保存");
    submit.setObjectName("primary");
    layout->addRow(&submit);
    QObject::connect(&submit, &QPushButton::clicked, &dialog, &QDialog::accept);
    Json edit;
    if (dialog.exec() == QDialog::Accepted)
    {
        edit["name"] = name.text().toStdString();
        edit["note"] = note.toPlainText().toStdString();
        edit["locked"] = locked.isChecked();
    }
    return edit;
}
} // namespace

void LibraryWindow::ShowSaves()
{
    const auto installation = programs_->currentData().toString().toStdString();
    if (!Current() || installation.empty())
    {
        QMessageBox::information(this, "存档与快照", "请先选择要管理的安装实例。");
        return;
    }
    const auto game = *Current();
    const auto executable = programs_->currentData(Qt::ToolTipRole).toString();
    Saves saves(library_.File());
    TaskDialog dialog(this);
    dialog.setWindowTitle("存档与快照 · " + QString::fromStdString(game.title));
    dialog.resize(900, 550);
    dialog.setStyleSheet(
        "QDialog {background:#f5f8fc;} QTableWidget {background:white; border:1px solid #dce5f0;}"
        "QHeaderView::section {background:#edf3fb; padding:8px; border:none; color:#526e90;}"
        "QTableWidget::item:selected {background:#dcecff; color:#165aab;}");
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    auto* header = new QHBoxLayout;
    QLabel title(programs_->currentText());
    title.setTextFormat(Qt::PlainText);
    title.setObjectName("title");
    title.setToolTip(executable);
    title.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    header->addWidget(&title, 1);
    QPushButton rules("存档规则"), refresh("刷新"), backup("立即备份"), resume("继续恢复"), rollback("回滚");
    QPushButton syncButton("Git 同步");
    backup.setObjectName("primary");
    header->addWidget(&rules);
    header->addWidget(&syncButton);
    header->addWidget(&refresh);
    header->addWidget(&backup);
    header->addWidget(&resume);
    header->addWidget(&rollback);
    layout->addLayout(header);
    QLabel summary;
    summary.setTextFormat(Qt::PlainText);
    summary.setWordWrap(true);
    layout->addWidget(&summary);
    QTableWidget table(0, 6);
    table.setHorizontalHeaderLabels(QStringList()
                                    << "创建时间" << "快照名称" << "来源" << "游玩时长" << "大小" << "设备");
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSelectionMode(QAbstractItemView::SingleSelection);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.verticalHeader()->hide();
    table.horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table.setShowGrid(false);
    table.setColumnWidth(0, 185);
    table.setColumnWidth(2, 100);
    table.setColumnWidth(4, 112);
    layout->addWidget(&table, 1);
    QLabel note;
    note.setTextFormat(Qt::PlainText);
    note.setWordWrap(true);
    note.setMaximumHeight(52);
    note.setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(&note);
    auto* bar = new QHBoxLayout;
    QPushButton edit("名称与备注"), compare("比较"), output("导出"), restore("恢复…"), close("关闭");
    bar->addWidget(&edit);
    bar->addWidget(&compare);
    bar->addWidget(&output);
    bar->addWidget(&restore);
    bar->addStretch();
    bar->addWidget(&close);
    layout->addLayout(bar);
    Json info, rows;
    auto read = [&](Result<Json> result, Json& value)
    {
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return false;
        }
        value = std::get<Json>(std::move(result));
        return true;
    };
    auto selection = [&]
    {
        const int i = table.currentRow();
        const bool valid = i >= 0 && i < table.rowCount() && static_cast<size_t>(i) < rows.size();
        const bool ready = valid && !info.at("rules").is_null() && info.at("recovery_installation") == "";
        edit.setEnabled(valid);
        output.setEnabled(valid);
        compare.setEnabled(ready);
        restore.setEnabled(ready);
        note.setText(valid ? Text(rows.at(i), "note") : "");
        note.setToolTip(note.text());
    };
    auto reload = [&](const std::string& selected = "")
    {
        table.setRowCount(0);
        if (!read(saves.Rules(installation), info) || !read(saves.List(installation), rows))
        {
            return false;
        }
        const auto& pending = info.at("recovery_installation");
        const bool clear = pending == "";
        rules.setEnabled(clear);
        syncButton.setEnabled(clear);
        backup.setVisible(clear);
        backup.setEnabled(!info.at("rules").is_null());
        resume.setVisible(pending == installation);
        rollback.setVisible(pending == installation);
        summary.setText(clear                     ? Summary(info)
                        : pending == installation ? "上次恢复未完成，请续办或回滚。"
                                                  : "请切换到开始恢复的安装实例。");
        summary.setToolTip(SaveLocations(info));
        table.setRowCount(static_cast<int>(rows.size()));
        int chosen = 0;
        for (int i = 0; i < table.rowCount(); ++i)
        {
            const auto& row = rows.at(i);
            if (row.at("id") == selected)
            {
                chosen = i;
            }
            auto name = Text(row, "name");
            if (name.isEmpty())
            {
                name = "未命名";
            }
            if (row.at("locked"))
            {
                name.prepend("锁定 · ");
            }
            if (row.at("current"))
            {
                name.prepend("当前 · ");
            }
            const auto& kind = row.at("kind");
            auto values = QStringList() << history::Time(row.at("created_at")) << name
                                        << (kind == "automatic" ? "自动"
                                            : kind == "manual"  ? "手动"
                                                                : "恢复前")
                                        << history::Duration(row.at("seconds"))
                                        << QLocale().formattedDataSize(row.at("size").get<qint64>())
                                        << Text(row, "device_id").left(8);
            for (int j = 0; j < table.columnCount(); ++j)
            {
                auto* item = new QTableWidgetItem(values[j]);
                item->setToolTip(j == 5 ? Text(row, "device_id") : Text(row, "id"));
                table.setItem(i, j, item);
            }
        }
        if (!rows.empty())
        {
            table.selectRow(chosen);
        }
        selection();
        return true;
    };
    auto run = [&](const QString& status, auto task, auto done)
    {
        summary.setText(status);
        dialog.setEnabled(false);
        RunAsync(dialog, task,
                 [&, done](Result<Json> result)
                 {
                     dialog.setEnabled(true);
                     Json value;
                     if (!read(std::move(result), value))
                     {
                         reload();
                         return;
                     }
                     summary.setText(Summary(info));
                     done(value);
                 });
    };
    auto selected = [&]
    {
        return rows.at(table.currentRow()).at("id").get<std::string>();
    };
    connect(&table, &QTableWidget::itemSelectionChanged, &dialog, selection);
    connect(&close, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(&refresh, &QPushButton::clicked, &dialog,
            [&]
            {
                reload();
            });
    connect(&rules, &QPushButton::clicked, &dialog,
            [&]
            {
                Json detected;
                if (read(saves.Rules(installation, true), detected) &&
                    EditSaveRules(dialog, saves, detected, executable))
                {
                    reload();
                }
            });
    connect(&backup, &QPushButton::clicked, &dialog,
            [&]
            {
                run(
                    "正在核对并备份存档…",
                    [=]
                    {
                        return saves.Backup(installation);
                    },
                    [&](const Json& item)
                    {
                        reload(item.at("id"));
                        summary.setText(item.at("unchanged") ? "存档内容未变，已选中原快照。" : "备份完成。");
                    });
            });
    connect(&edit, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto& row = rows.at(table.currentRow());
                const auto changes = EditDetails(dialog, row);
                Json result;
                if (!changes.is_null() && read(saves.Edit(selected(), row.at("revision"), changes), result))
                {
                    reload(result.at("id"));
                }
            });
    connect(&compare, &QPushButton::clicked, &dialog,
            [&]
            {
                run(
                    "正在比较本机存档…",
                    [=, id = selected()]
                    {
                        return saves.Compare(installation, "", id);
                    },
                    [&](const Json& changes)
                    {
                        Difference(dialog, changes, QString());
                    });
            });
    connect(&output, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto folder =
                    QFileDialog::getExistingDirectory(&dialog, "选择导出目录，快照将写入新子目录");
                if (!folder.isEmpty())
                {
                    const auto id = selected();
                    const auto path = std::filesystem::path(folder.toStdWString()) / id;
                    run(
                        "正在导出并校验快照…",
                        [=]
                        {
                            return saves.Export(id, path);
                        },
                        [&](const Json& item)
                        {
                            summary.setText("已导出到 " + Text(item, "directory"));
                        });
                }
            });
    auto preview = [&](const std::string& mode, const QString& action)
    {
        RestoreRequest request;
        request.preview = true;
        request.installation = installation;
        request.recovery = mode;
        if (mode.empty())
        {
            request.snapshot = selected();
        }
        run(
            "正在检查进程、存档和空间…",
            [=]
            {
                return saves.Restore(request);
            },
            [&, request, action](const Json& plan)
            {
                if (!Difference(dialog, plan, action))
                {
                    reload();
                    return;
                }
                auto apply = request;
                apply.preview = false;
                apply.confirmed = true;
                apply.plan = plan.at("plan");
                apply.allowSteam = plan.at("steam_backup_only");
                run(
                    "正在写入并复核存档，请勿启动游戏…",
                    [=]
                    {
                        return saves.Restore(apply);
                    },
                    [&](const Json& item)
                    {
                        reload(item.at("snapshot_id"));
                        summary.setText("恢复完成，已经逐项校验。");
                    });
            });
    };
    connect(&syncButton, &QPushButton::clicked, &dialog,
            [&]
            {
                ManageSync(dialog, library_.File(), installation, info.at("edition_id"));
                reload();
            });
    connect(&restore, &QPushButton::clicked, &dialog,
            [&]
            {
                preview("", "保留当前进度并恢复");
            });
    connect(&resume, &QPushButton::clicked, &dialog,
            [&]
            {
                preview("resume", "继续恢复");
            });
    connect(&rollback, &QPushButton::clicked, &dialog,
            [&]
            {
                preview("rollback", "回滚到恢复前");
            });
    if (reload())
    {
        dialog.exec();
    }
    Refresh(game.id);
}
