#include "components/widgets.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include "async.hpp"
#include "history.hpp"
#include "removal.hpp"
#include "save_rules.hpp"
#include "sync.hpp"
#include "task_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <memory>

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
        return Ui("请先确认存档位置，再创建第一份快照。",
                  "Confirm save locations before creating a snapshot.",
                  "最初のスナップショットの前に保存先を確認してください。");
    }
    const auto state = info.value("last_result", "");
    QStringList labels;
    labels << QString(Ui("%1 个位置", "%1 locations", "%1 か所")).arg(info.at("resolved").size());
#ifdef Q_OS_WIN
    if (rules.at("auto_exit"))
    {
        labels << Ui("退出后备份", "Back up on exit", "終了後に保存");
    }
#endif
    if (info.at("steam_backup_only"))
    {
        labels << Ui("Steam 默认仅备份", "Steam backup only by default", "Steam は既定でバックアップのみ");
    }
    if (info.at("activity") == "pending")
    {
        labels << Ui("等待写入稳定", "Waiting for stable files", "書き込み待ち");
    }
    else if (!state.empty())
    {
        labels << (state == "saved" ? Ui("自动备份已完成", "Auto backup complete", "自動保存完了")
                   : state == "unchanged"
                       ? Ui("存档未变", "No changes", "変更なし")
                       : Ui("自动备份 · ", "Auto backup · ", "自動保存 · ") + QString::fromStdString(state));
    }
    return labels.join("    ·    ");
}

bool Difference(QWidget& parent, const Json& result, const QString& action)
{
    const bool restore = !action.isEmpty();
    const auto& changes = restore ? result.at("changes") : result;
    QDialog dialog(&parent);
    dialog.setWindowTitle(restore ? Ui("核对恢复计划", "Review restore plan", "復元計画の確認")
                                  : Ui("与本机进度比较", "Compare with local saves", "現在のデータと比較"));
    dialog.resize(670, 420);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(18, 18, 18, 18);
    QLabel summary(QString(Ui("%1 项变化", "%1 changes", "%1 件の変更")).arg(changes.size()));
    SetRole(summary, desktop::TextRole::Title);
    layout->addWidget(&summary);
    QPlainTextEdit details;
    details.setReadOnly(true);
    QStringList lines;
    if (restore)
    {
        if (result.at("shared"))
        {
            lines << Ui("从兼容版本恢复", "Restore from a compatible edition", "互換版から復元")
                  << Text(result, "source_edition_id") + " → " + Text(result, "edition_id") << "";
        }
        lines << SaveLocations(result) << "";
    }
    lines << history::Changes(changes);
    details.setPlainText(lines.join("\n"));
    layout->addWidget(&details);
    const bool steam = restore && result.at("steam_backup_only") && result.at("recovery") == "";
    QCheckBox cloud(Ui("已核对 Steam Cloud 状态，允许覆盖本机存档",
                       "I checked Steam Cloud and allow local saves to be overwritten",
                       "Steam Cloud を確認し、上書きを許可します"));
    if (steam)
    {
        layout->addWidget(&cloud);
    }
    auto* bar = new QHBoxLayout;
    bar->addStretch();
    QPushButton cancel(restore ? Ui("取消", "Cancel", "キャンセル") : Ui("关闭", "Close", "閉じる")),
        ok(action);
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
    dialog.setWindowTitle(Ui("快照信息", "Snapshot details", "スナップショット情報"));
    dialog.resize(450, 290);
    auto* layout = new QFormLayout(&dialog);
    QLineEdit name(Text(row, "name"));
    QPlainTextEdit note(Text(row, "note"));
    QCheckBox locked(Ui("锁定，自动清理时保留", "Lock to prevent automatic removal", "自動削除を防止"));
    locked.setChecked(row.at("locked"));
    layout->addRow(Ui("名称", "Name", "名前"), &name);
    layout->addRow(Ui("备注", "Note", "メモ"), &note);
    layout->addRow(&locked);
    QPushButton submit(Ui("保存", "Save", "保存"));
    submit.setObjectName("primary");
    SetRole(submit, desktop::ButtonRole::Primary);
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

void LibraryWindow::ShowSaves(const std::string& initial, SaveAction shortcut)
{
    const auto installation = programs_->currentData().toString().toStdString();
    if (!Current() || installation.empty())
    {
        QMessageBox::information(this, Ui("存档与快照", "Saves", "セーブ"),
                                 Ui("请先选择要管理的安装实例。", "Choose an installation first.",
                                    "インストール先を選択してください。"));
        return;
    }
    const auto game = *Current();
    const auto executable = programs_->currentData(Qt::ToolTipRole).toString();
    Saves saves(library_.File());
    TaskDialog dialog(this);
    dialog.setWindowTitle(Ui("存档与快照 · ", "Saves · ", "セーブ · ") + QString::fromStdString(game.title));
    dialog.resize(1000, 550);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    auto* header = new QHBoxLayout;
    QLabel title(programs_->currentText());
    title.setTextFormat(Qt::PlainText);
    SetRole(title, desktop::TextRole::Title);
    title.setToolTip(executable);
    title.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    header->addWidget(&title, 1);
    QPushButton rules(Ui("存档规则", "Save rules", "保存ルール")), refresh(Ui("刷新", "Refresh", "更新")),
        backup(Ui("立即备份", "Back up now", "今すぐ保存")), resume(Ui("继续恢复", "Resume", "再開")),
        rollback(Ui("回滚", "Roll back", "ロールバック"));
    QPushButton syncButton(Ui("同步目标", "Sync targets", "同期先"));
    backup.setObjectName("primary");
    SetRole(backup, desktop::ButtonRole::Primary);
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
    QTableWidget table(0, 8);
    table.setHorizontalHeaderLabels(
        QStringList() << Ui("创建时间", "Created", "作成日時") << Ui("快照名称", "Snapshot", "名前")
                      << Ui("来源", "Source", "種類") << Ui("游玩时长", "Playtime", "プレイ時間")
                      << Ui("大小", "Size", "サイズ") << Ui("设备", "Device", "デバイス")
                      << Ui("上次同步", "Last sync", "前回の同期") << Ui("版本", "Edition", "バージョン"));
    table.horizontalHeader()->moveSection(7, 2);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSelectionMode(QAbstractItemView::SingleSelection);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.verticalHeader()->hide();
    table.horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table.setShowGrid(false);
    table.setColumnWidth(0, 185);
    table.setColumnWidth(2, 100);
    table.setColumnWidth(4, 112);
    table.setColumnWidth(6, 160);
    layout->addWidget(&table, 1);
    QLabel note;
    note.setTextFormat(Qt::PlainText);
    note.setWordWrap(true);
    note.setMaximumHeight(52);
    note.setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(&note);
    auto* bar = new QHBoxLayout;
    QPushButton edit(Ui("名称与备注", "Name and note", "名前とメモ")), compare(Ui("比较", "Compare", "比較")),
        output(Ui("导出", "Export", "書き出し")), restore(Ui("恢复…", "Restore…", "復元…")),
        remove(Ui("移除快照…", "Remove snapshot…", "保存を削除…")), close(Ui("关闭", "Close", "閉じる"));
    SetRole(remove, desktop::ButtonRole::Destructive);
    bar->addWidget(&edit);
    QPushButton pictures;
    pictures.setObjectName("snapshotGallery");
    bar->addWidget(&pictures);
    bar->addWidget(&compare);
    bar->addWidget(&output);
    bar->addWidget(&restore);
    bar->addWidget(&remove);
#ifndef Q_OS_WIN
    // 核心仅在能核实进程已退出时允许覆盖，其他平台仍可导出到新目录。
    restore.hide();
    resume.hide();
    rollback.hide();
#endif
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
        edit.setEnabled(valid && !rows.at(i).at("shared").get<bool>());
        remove.setEnabled(edit.isEnabled());
        const auto count = valid ? rows.at(i).at("screenshots").size() : 0;
        pictures.setText(QString(Ui("截图 (%1)", "Screenshots (%1)", "画像 (%1)")).arg(count));
        pictures.setEnabled(count > 0);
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
#ifdef Q_OS_WIN
        resume.setVisible(pending == installation);
        rollback.setVisible(pending == installation);
#endif
        summary.setText(clear ? Summary(info)
                        : pending == installation
                            ? Ui("上次恢复未完成，请续办或回滚。", "Restore incomplete. Resume or roll back.",
                                 "復元未完了。再開またはロールバックしてください。")
                            : Ui("请切换到开始恢复的安装实例。", "Switch to the original installation.",
                                 "復元を開始したインストール先を選択してください。"));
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
                name = Ui("未命名", "Unnamed", "名称未設定");
            }
            if (row.at("locked"))
            {
                name.prepend(Ui("锁定 · ", "Locked · ", "ロック · "));
            }
            if (row.at("remote_deleted"))
            {
                name.prepend(Ui("仅本机保留 · ", "Local copy only · ", "端末のみ · "));
            }
            if (row.at("current"))
            {
                name.prepend(Ui("当前 · ", "Current · ", "現在 · "));
            }
            const auto& kind = row.at("kind");
            QStringList targets, checked;
            for (const auto& entry : row.at("sync"))
            {
                const auto state = entry.at("state") == "present"   ? Ui("已保存", "Saved", "保存済み")
                                   : entry.at("state") == "deleted" ? Ui("已删除", "Deleted", "削除済み")
                                                                    : Ui("已淘汰", "Expired", "期限切れ");
                const auto line = Text(entry, "remote") + " · " + state;
                targets << line;
                checked << line + "    " + history::Time(entry.at("checked_at"));
            }
            auto edition = Text(row, "edition_name");
            if (row.at("shared"))
            {
                edition.prepend(Ui("共享 · ", "Shared · ", "共有 · "));
            }
            auto values = QStringList()
                          << history::Time(row.at("created_at")) << name
                          << (kind == "automatic" ? Ui("自动", "Auto", "自動")
                              : kind == "manual"  ? Ui("手动", "Manual", "手動")
                                                  : Ui("恢复前", "Pre-restore", "復元前"))
                          << history::Duration(row.at("seconds"))
                          << QLocale().formattedDataSize(row.at("size").get<qint64>())
                          << Text(row, "device_id").left(8)
                          << (targets.empty() ? Ui("无记录", "No record", "記録なし") : targets.join("  /  "))
                          << edition;
            for (int j = 0; j < table.columnCount(); ++j)
            {
                auto* item = new QTableWidgetItem(values[j]);
                item->setToolTip(j == 7   ? edition.toHtmlEscaped() + "\n" + Text(row, "edition_id")
                                 : j == 6 ? checked.join("\n").toHtmlEscaped()
                                 : j == 5 ? Text(row, "device_id")
                                          : Text(row, "id"));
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
    connect(&pictures, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto id = selected();
                ShowGallery(id);
                reload(id);
            });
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
                const auto launch = [this, installation]
                {
                    // 复用原启动确认、方案审阅和进度检查。弹窗期间切换安装实例时不能启动其他作品。
                    if (programs_->currentData().toString().toStdString() == installation)
                    {
                        // 监控弹窗已经选择了权限和范围，不能再发起第二次自动监控。
                        StartGame(false);
                    }
                };
                if (read(saves.Rules(installation, true), detected) &&
                    EditSaveRules(dialog, saves, detected, executable, launch))
                {
                    reload();
                }
            });
    connect(&backup, &QPushButton::clicked, &dialog,
            [&]
            {
                run(
                    Ui("正在核对并备份存档…", "Checking and backing up…", "確認とバックアップ中…"),
                    [=]
                    {
                        return saves.Backup(installation);
                    },
                    [&](const Json& item)
                    {
                        reload(item.at("id"));
                        summary.setText(item.at("unchanged")
                                            ? Ui("存档内容未变，已选中原快照。",
                                                 "Unchanged. Original snapshot selected.",
                                                 "変更なし。元の記録を選択しました。")
                                            : Ui("备份完成。", "Backup complete.", "バックアップ完了。"));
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
    connect(&remove, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto id = selected();
                const auto revision = rows.at(table.currentRow()).at("revision").get<std::int64_t>();
                Removal preview;
                preview.preview = true;
                Json plan;
                if (!read(saves.Remove(id, revision, preview), plan))
                {
                    reload();
                    return;
                }
                const auto caption = Ui("移除快照", "Remove snapshot", "保存を削除");
                if (plan.at("protected"))
                {
                    const auto reason =
                        plan.at("recovery") ? Ui("请先完成恢复或回滚。", "Finish recovery or rollback first.",
                                                 "先に復元またはロールバックを完了してください。")
                        : plan.at("current")
                            ? Ui("当前进度不能移除。", "The current snapshot cannot be removed.",
                                 "現在の保存は削除できません。")
                        : plan.at("locked") ? Ui("请先解除快照锁定。", "Unlock the snapshot first.",
                                                 "先にロックを解除してください。")
                                            : Ui("请先解除路线关联。", "Unlink the route first.",
                                                 "先にルートの関連付けを解除してください。");
                    QMessageBox::information(&dialog, caption, reason);
                    return;
                }
                const auto impact =
                    QString(Ui("从本机时间线移除 %1 的快照？\n%2 个文件，共 %3。保留实际存档和共享内容。\n%4",
                               "Remove the snapshot from %1 on this device?\n%2 files, %3. Keep live saves "
                               "and shared content.\n%4",
                               "%1 の保存をこの端末の履歴から削除しますか？\n%2 "
                               "ファイル、%3。セーブと共有データは保持されます。\n%4"))
                        .arg(history::Time(plan.at("created_at")))
                        .arg(plan.at("count").get<qulonglong>())
                        .arg(QLocale().formattedDataSize(plan.at("size").get<qint64>()),
                             QString::fromStdString(id));
                const auto request = ConfirmRemoval(&dialog, caption, impact, plan.at("can_propagate"));
                if (request.confirmed)
                {
                    read(saves.Remove(id, revision, request), plan);
                    reload();
                }
            });
    connect(&compare, &QPushButton::clicked, &dialog,
            [&]
            {
                run(
                    Ui("正在比较本机存档…", "Comparing local saves…", "比較中…"),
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
                const auto folder = QFileDialog::getExistingDirectory(
                    &dialog,
                    Ui("选择导出目录，快照将写入新子目录", "Choose a folder for the new snapshot directory",
                       "新しい保存用フォルダーの作成先"));
                if (!folder.isEmpty())
                {
                    const auto id = selected();
                    const auto path = FilePath(folder) / id;
                    run(
                        Ui("正在导出并校验快照…", "Exporting and verifying…", "書き出しと検証中…"),
                        [=]
                        {
                            return saves.Export(id, path);
                        },
                        [&](const Json& item)
                        {
                            summary.setText(Ui("已导出到 ", "Exported to ", "書き出し先 ") +
                                            Text(item, "directory"));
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
            Ui("正在检查进程、存档和空间…", "Checking processes, saves and disk space…",
               "プロセスと空き容量を確認中…"),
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
                    Ui("正在写入并复核存档，请勿启动游戏…", "Writing and verifying. Do not start the game…",
                       "書き込みと検証中。ゲームを起動しないでください…"),
                    [=]
                    {
                        return saves.Restore(apply);
                    },
                    [&](const Json& item)
                    {
                        reload(item.at("current_id"));
                        summary.setText(Ui("恢复完成，已经逐项校验。", "Restore complete and verified.",
                                           "復元と検証が完了しました。"));
                    });
            });
    };
    connect(&syncButton, &QPushButton::clicked, &dialog,
            [&]
            {
                ManageSync(dialog, library_.File(), installation, info.at("edition_id"), info.at("game_id"));
                reload();
            });
    connect(&restore, &QPushButton::clicked, &dialog,
            [&]
            {
                preview("", Ui("保留当前进度并恢复", "Back up and restore", "保存して復元"));
            });
    connect(&resume, &QPushButton::clicked, &dialog,
            [&]
            {
                preview("resume", Ui("继续恢复", "Resume", "再開"));
            });
    connect(&rollback, &QPushButton::clicked, &dialog,
            [&]
            {
                preview("rollback", Ui("回滚到恢复前", "Roll back to previous saves", "復元前に戻す"));
            });
    if (reload(initial))
    {
        // 从时间线直达原操作，恢复仍须重新选中同一快照，并核对差异计划。
        if (shortcut == SaveAction::Restore && restore.isEnabled() && selected() == initial)
        {
            QTimer::singleShot(0, &restore, &QPushButton::click);
        }
        else if (shortcut == SaveAction::Backup)
        {
            QTimer::singleShot(0, &backup, &QPushButton::click);
        }
        else if (shortcut == SaveAction::Rules)
        {
            QTimer::singleShot(0, &rules, &QPushButton::click);
        }
        else if (shortcut == SaveAction::Sync)
        {
            QTimer::singleShot(0, &syncButton, &QPushButton::click);
        }
        dialog.exec();
    }
    Refresh(game.id);
}

void LibraryWindow::OpenSaveFolder()
{
    const auto installation = programs_->currentData().toString().toStdString();
    if (!Current() || installation.empty())
    {
        return;
    }
    const auto result = Saves(library_.File()).Rules(installation);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
        return;
    }
    QStringList paths;
    for (const auto& root : std::get<Json>(result).at("resolved"))
    {
        if (root.at("kind") == "registry")
        {
            continue;
        }
        const QFileInfo location(Text(root, "location"));
        const auto path = root.at("kind") == "file" ? location.absolutePath() : location.absoluteFilePath();
        if (location.isAbsolute() && QFileInfo(path).isDir() && !paths.contains(path))
        {
            paths << path;
        }
    }
    if (paths.isEmpty())
    {
        Notify(*this, Ui("没有可打开的存档目录，请检查存档规则", "No save folder found. Check save rules.",
                         "保存ルールを確認してください"));
        return;
    }
    const auto path = paths.size() == 1
                          ? paths.front()
                          : QInputDialog::getItem(this, brandName, Ui("存档目录", "Save folder", "保存先"),
                                                  paths, 0, false);
    if (!path.isEmpty() && !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
    {
        Notify(*this, Ui("无法打开存档目录", "Cannot open save folder", "保存先を開けません"));
    }
}

namespace
{
// 只把已关联版本的快照按稳定 ID 合并，兼容版本和未经核对的目标不推测远端状态。
void FillTimeline(QTableWidget* table, const Json& localRows, const Json* archive, const QString& edition)
{
    QMap<QString, const Json*> remote;
    if (archive)
    {
        for (const auto& row : archive->at("snapshots"))
        {
            if (Text(row, "edition_id") == edition)
            {
                remote.insert(Text(row, "id"), &row);
            }
        }
    }
    const auto append = [&](const Json& row, bool local, const Json* match)
    {
        QStringList states;
        if (match && match->at("conflict"))
        {
            states << Ui("存在冲突", "Conflict", "競合あり");
        }
        if (!local)
        {
            states << Ui("仅远端", "Remote only", "同期先のみ");
        }
        else if (match)
        {
            states << Ui("已同步", "Synced", "同期済み");
        }
        else if (archive && !row.at("shared").get<bool>())
        {
            states << Ui("仅本地", "Local only", "ローカルのみ");
        }
        else
        {
            for (const auto& saved : row.at("sync"))
            {
                states << Text(saved, "remote") + " · " +
                              (saved.at("state") == "present"   ? Ui("已同步", "Synced", "同期済み")
                               : saved.at("state") == "deleted" ? Ui("已删除", "Deleted", "削除済み")
                                                                : Ui("已淘汰", "Expired", "期限切れ"));
            }
        }
        const int i = table->rowCount();
        table->insertRow(i);
        auto* time = new QTableWidgetItem(history::Time(row.at("created_at")));
        if (local)
        {
            time->setData(Qt::UserRole, Text(row, "id"));
        }
        if (match)
        {
            time->setData(Qt::UserRole + 1, Text(*match, "id"));
        }
        table->setItem(i, 0, time);
        table->setItem(i, 1, new QTableWidgetItem(QLocale().formattedDataSize(row.at("size").get<qint64>())));
        auto* state = new QTableWidgetItem(
            states.isEmpty()
                ? QString(Ui("本地 · 远端未核对", "Local · remote unchecked", "ローカル・未確認"))
                : states.join(" / "));
        state->setToolTip(state->text().toHtmlEscaped());
        table->setItem(i, 2, state);
        table->setItem(i, 3, new QTableWidgetItem(local ? Text(row, "name") : Text(row, "id").left(8)));
    };
    for (const auto& row : localRows)
    {
        append(row, true, remote.take(Text(row, "id")));
    }
    for (const auto* row : remote)
    {
        append(*row, false, row);
    }
    table->sortItems(0, Qt::DescendingOrder);
}
} // namespace

void LibraryWindow::SaveTimeline(QWidget& page, const std::string& installation)
{
    auto* column = new QVBoxLayout(&page);
    if (installation.empty())
    {
        column->addWidget(
            new QLabel(Ui("先选择本机安装实例或关联程序。", "Choose an installation or link a program.",
                          "インストール先を選択してください。")));
        auto* choose = new QPushButton(Ui("选择版本", "Choose edition", "版を選択"));
        connect(choose, &QPushButton::clicked, launchOptions_, &QPushButton::click);
        column->addWidget(choose, 0, Qt::AlignLeft);
        column->addStretch();
        return;
    }
    auto* toolbar = new QWidget;
    auto* tools = new QGridLayout(toolbar);
    tools->setContentsMargins(0, 0, 0, 0);
    column->addWidget(toolbar);
    auto* table = new QTableWidget;
    table->setObjectName("saveTimeline");
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setAlternatingRowColors(true);
    table->setColumnCount(4);
    table->setHorizontalHeaderLabels({Ui("快照时间", "Snapshot", "作成時刻"), Ui("大小", "Size", "サイズ"),
                                      Ui("同步状态", "Sync status", "同期状況"), Ui("名称", "Name", "名前")});
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    column->addWidget(table, 1);
    auto action = [&](const char* label, SaveAction mode)
    {
        auto* button = new QPushButton(label);
        const int pos = tools->count();
        tools->addWidget(button, pos / 3, pos % 3);
        connect(button, &QPushButton::clicked, table,
                [this, table, installation, mode]
                {
                    if (programs_->currentData().toString().toStdString() == installation)
                    {
                        const auto* item = table->item(table->currentRow(), 0);
                        ShowSaves(item ? item->data(Qt::UserRole).toString().toStdString() : "", mode);
                    }
                });
        return button;
    };
    auto* backup = action(Ui("立即备份", "Back up now", "今すぐ保存"), SaveAction::Backup);
    backup->setObjectName("primary");
    SetRole(*backup, desktop::ButtonRole::Primary);
    auto* restore = action(Ui("恢复备份", "Restore", "復元"), SaveAction::Restore);
    restore->setObjectName("restoreTimeline");
    restore->setEnabled(false);
    auto* open = new QPushButton(Ui("打开存档目录", "Open folder", "保存先"));
    tools->addWidget(open, 0, 2);
    connect(open, &QPushButton::clicked, this, &LibraryWindow::OpenSaveFolder);
    action(Ui("存档设置", "Rules", "設定"), SaveAction::Rules);
    action(Ui("上传与下载", "Transfers", "送受信"), SaveAction::Sync);
    action(Ui("管理", "Manage", "管理"), SaveAction::Browse);
    table->setMinimumHeight(164);
    const Saves saves(library_.File());
    const auto rules = saves.Rules(installation);
    const auto* info = std::get_if<Json>(&rules);
    const bool configured = info && !info->at("rules").is_null() && info->at("recovery_installation") == "";
    backup->setEnabled(configured);
    auto result = saves.List(installation);
    auto* local = std::get_if<Json>(&result);
    auto* hint = desktop::Caption();
    hint->setText(!info                                   ? ErrorText(std::get<Error>(rules))
                  : std::holds_alternative<Error>(result) ? ErrorText(std::get<Error>(result))
                                                          : Summary(*info));
    column->addWidget(hint);
    if (!local || !info)
    {
        return;
    }
    const auto game = info->at("game_id").get<std::string>();
    const auto edition = info->at("edition_id").get<std::string>();
    const Sync service(library_.File());
    auto* target = new QComboBox;
    target->setObjectName("timelineTarget");
    target->setAccessibleName(Ui("检查已关联的存档目标", "Inspect linked saves", "連携先のセーブを確認"));
    target->addItem(Ui("本地记录", "Local history", "ローカル履歴"));
    const auto status = service.Status("", game);
    if (const auto* entries = std::get_if<Json>(&status))
    {
        for (const auto& entry : *entries)
        {
            const auto& state = entry.at("saves").at("state");
            if (entry.at("edition_id") == edition && entry.at("remote_edition") != "" &&
                state != "disabled" && state != "identity_conflict")
            {
                target->addItem(Text(entry, "remote"), Text(entry, "remote_edition"));
            }
        }
    }
    auto* check = new QPushButton(Ui("核对远端", "Check remote", "同期先を確認"));
    check->setObjectName("inspectTimeline");
    auto* transfer = new QPushButton(Ui("处理所选快照…", "Review transfer…", "選択した保存を確認…"));
    tools->addWidget(target, 2, 0);
    tools->addWidget(check, 2, 1);
    tools->addWidget(transfer, 2, 2);
    const bool linked = target->count() > 1;
    target->setVisible(linked);
    check->setVisible(linked);
    transfer->setVisible(linked);
    const auto render = [table, localRows = std::make_shared<const Json>(std::move(*local)), target, restore,
                         transfer, check](const Json* archive)
    {
        table->setRowCount(0);
        check->setEnabled(target->currentIndex() > 0);
        restore->setEnabled(false);
        transfer->setEnabled(false);
        FillTimeline(table, *localRows, archive, target->currentData().toString());
        if (table->rowCount())
        {
            table->selectRow(0);
        }
    };
    connect(table, &QTableWidget::currentCellChanged, table,
            [=]
            {
                const auto* row = table->item(table->currentRow(), 0);
                restore->setEnabled(configured && row && row->data(Qt::UserRole).isValid());
                transfer->setEnabled(row && row->data(Qt::UserRole + 1).isValid());
            });
    const auto summary = hint->text();
    connect(target, &QComboBox::currentIndexChanged, table,
            [=]
            {
                render(nullptr);
                hint->setText(summary);
            });
    connect(check, &QPushButton::clicked, table,
            [=]
            {
                target->setEnabled(false);
                check->setEnabled(false);
                transfer->setEnabled(false);
                hint->setText(Ui("正在核对远端快照…", "Checking snapshots…", "同期先を確認中…"));
                RunAsync(
                    *table,
                    [service, name = target->currentText().toStdString()]
                    {
                        return service.Inspect(name);
                    },
                    [=](const Result<Json>& response)
                    {
                        target->setEnabled(true);
                        const auto* archive = std::get_if<Json>(&response);
                        render(archive);
                        hint->setText(archive ? summary : ErrorText(std::get<Error>(response)));
                    });
            });
    connect(transfer, &QPushButton::clicked, table,
            [this, table, target, installation, edition, game]
            {
                const auto* item = table->item(table->currentRow(), 0);
                if (item && item->data(Qt::UserRole + 1).isValid() && Current() && Current()->id == game &&
                    programs_->currentData().toString().toStdString() == installation)
                {
                    ManageSync(*this, library_.File(), installation, edition, game,
                               target->currentText().toStdString(), "saves",
                               item->data(Qt::UserRole + 1).toString().toStdString());
                    Refresh(game);
                }
            });
    render(nullptr);
}
