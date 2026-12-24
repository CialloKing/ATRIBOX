#include "application/collections.hpp"
#include "application/sync.hpp"
#include "async.hpp"
#include "sync.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDateTime>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>
#include <map>
#include <set>

using namespace atri;
using Json = Sync::Json;
QString SyncLabel(const std::string& state)
{
    if (state == "synced")
    {
        return Ui("已同步", "Synced", "同期済み");
    }
    if (state == "pending_upload")
    {
        return Ui("待上传", "Pending upload", "送信待ち");
    }
    if (state == "pending_download")
    {
        return Ui("待下载", "Pending download", "受信待ち");
    }
    if (state == "identity_conflict")
    {
        return Ui("身份冲突", "Identity conflict", "識別の競合");
    }
    if (state == "fork")
    {
        return Ui("有分叉", "Forked", "分岐あり");
    }
    if (state == "failed")
    {
        return Ui("失败", "Failed", "失敗");
    }
    if (state == "disabled")
    {
        return Ui("未启用", "Disabled", "無効");
    }
    return Ui("未同步", "Not synced", "未同期");
}

namespace
{
QString Text(const Json& value)
{
    return QString::fromStdString(value.get<std::string>());
}

QString Summary(const Json& state)
{
    const auto incoming =
        state.at("download").is_null() ? QString("—") : QString::number(state.at("download").get<int>());
    return QString("%1   ↑%2  ↓%3")
        .arg(SyncLabel(state.at("state")))
        .arg(state.at("upload").get<int>())
        .arg(incoming);
}

QString Detail(const Json& state)
{
    const auto& last = state.at("last_sync");
    auto time = last.is_null()
                    ? QString("—")
                    : QDateTime::fromSecsSinceEpoch(last.get<qint64>()).toString("yyyy-MM-dd HH:mm");
    if (state.at("error") != "")
    {
        time += "  ·  " + SyncFailureText(state);
    }
    return time;
}

QString PreviewDetails(const Json& plan, const Json& rows)
{
    std::map<std::string, QString> names;
    for (const auto& row : rows)
    {
        names.emplace(row.at("edition_id").get<std::string>(),
                      Text(row.at("title")) + " · " + Text(row.at("edition")));
    }
    QStringList lines;
    for (const auto& item : plan.at("items"))
    {
        const auto edition = item.value("edition_id", "");
        const auto name =
            names.contains(edition)
                ? names.at(edition)
                : QString::fromStdString(item.value("remote_title", item.value("remote_game", "")));
        if (!item.at("ok").get<bool>())
        {
            const auto& error = item.at("error");
            lines << name + "    " + ErrorText(Error(0, error.at("code"), error.value("message", "")));
            continue;
        }
        const auto remote = Text(item.at("remote_edition"));
        const auto title = item.at("identity_match") == "restore"
                               ? Ui("恢复入库    ", "Restore to library    ", "再登録    ") + name
                               : name + "  →  " + Text(item.at("remote_title"));
        lines << title + " · " + (remote.isEmpty() ? QString(Ui("未关联", "Unlinked", "未連携")) : remote);
        for (const auto& [module, counts] : item.at("range").items())
        {
            const auto label =
                module == "sessions" ? Ui("时间", "Playtime", "時間") : Ui("存档", "Saves", "セーブ");
            lines << QString("    %1   ↑%2   ↓%3")
                         .arg(label)
                         .arg(counts.at("upload").get<int>())
                         .arg(counts.at("download").get<int>());
        }
    }
    return lines.join("\n");
}

QString Preview(const Json& plan)
{
    int uploaded = 0, downloaded = 0, expired = 0, removed = 0, imported = 0;
    std::set<std::string> restored;
    for (const auto& item : plan.at("items"))
    {
        if (!item.contains("range"))
        {
            continue;
        }
        imported += item.value("identity_match", "") == "import";
        if (item.at("identity_match") == "restore")
        {
            restored.insert(item.at("game_id"));
        }
        for (const auto& counts : item.at("range"))
        {
            uploaded += counts.value("upload", 0);
            downloaded += counts.value("download", 0);
            expired += counts.value("expire", 0);
            removed += counts.value("delete", 0);
        }
    }
    auto summary =
        QString(Ui("%1 个版本，新增档案版本 %2 个。上传 %3 条，下载 %4 条，淘汰 %5 份，传播删除 %6 "
                   "份。跳过冲突 %7 项。",
                   "%1 editions, %2 new in library. Upload %3, download %4, expire %5, propagate %6 "
                   "deletions. Skip %7 conflicts.",
                   "%1 版、うち新規 %2 版。送信 %3、受信 %4、期限切れ %5、削除通知 %6。競合 %7 件を除外。"))
            .arg(plan.at("items").size())
            .arg(imported)
            .arg(uploaded)
            .arg(downloaded)
            .arg(expired)
            .arg(removed)
            .arg(plan.at("conflicts").size());
    if (!restored.empty())
    {
        summary += QString(Ui("\n恢复入库 %1 部作品，保留本机历史，不重新关联程序。",
                              "\nRestore %1 games with local history. Programs stay unlinked.",
                              "\n%1 作品を履歴とともに再登録します。プログラムは再連携しません。"))
                       .arg(restored.size());
    }
    return summary;
}
} // namespace

void SyncCenter(QWidget& parent, const std::filesystem::path& file)
{
    TaskDialog dialog(&parent);
    dialog.setObjectName("syncCenter");
    dialog.setWindowTitle(Ui("同步中心", "Sync center", "同期センター"));
    dialog.resize(970, 590);
    QVBoxLayout layout(&dialog);
    layout.setContentsMargins(20, 18, 20, 18);
    layout.setSpacing(12);
    QHBoxLayout header;
    QComboBox target, modules, scope, collection, instance;
    target.setObjectName("syncTarget");
    QPushButton add(Ui("添加目标", "Add target", "同期先を追加")),
        configure(Ui("同步策略", "Settings", "同期設定")), unlink(Ui("解除关联", "Unlink", "連携解除")),
        advanced(Ui("检查与导入", "Inspect and import", "確認・取り込み"));
    header.addWidget(&target, 1);
    header.addWidget(&add);
    header.addWidget(&configure);
    header.addWidget(&unlink);
    header.addWidget(&advanced);
    layout.addLayout(&header);
    QLabel status, details;
    for (auto* label : {&status, &details})
    {
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    layout.addWidget(&status);
    QHBoxLayout filters;
    QLineEdit search;
    search.setPlaceholderText(Ui("筛选作品或版本", "Filter game or edition", "作品・版で検索"));
    QPushButton refresh(Ui("刷新状态", "Refresh", "更新"));
    filters.addWidget(&search, 1);
    filters.addWidget(&refresh);
    QPushButton check(Ui("检查待下载", "Check incoming", "受信を確認"));
    filters.addWidget(&check);
    layout.addLayout(&filters);
    QTableWidget table;
    table.setObjectName("syncStateTable");
    table.setColumnCount(5);
    table.setHorizontalHeaderLabels({Ui("作品", "Game", "作品"), Ui("版本", "Edition", "版"),
                                     Ui("身份", "Identity", "識別"), Ui("游戏时间", "Playtime", "プレイ時間"),
                                     Ui("游戏存档", "Saves", "セーブ")});
    table.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table.verticalHeader()->hide();
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSelectionMode(QAbstractItemView::ExtendedSelection);
    table.setAlternatingRowColors(true);
    layout.addWidget(&table, 1);
    layout.addWidget(&details);
    QHBoxLayout actions;
    QPushButton routes(Ui("作品策略", "Game policy", "作品設定")),
        link(Ui("核对身份", "Match identity", "識別を確認")),
        history(Ui("存档与分叉", "Save forks", "セーブ分岐"));
    actions.addWidget(&routes);
    actions.addWidget(&link);
    actions.addWidget(&history);
    actions.addStretch();
    actions.addWidget(new QLabel(Ui("↑ 待上传   ↓ 待下载   — 未检查", "↑ Upload   ↓ Download   — Unknown",
                                    "↑ 送信   ↓ 受信   — 未確認")));
    layout.addLayout(&actions);

    modules.setObjectName("syncModules");
    modules.addItem(Ui("游戏时间", "Playtime", "プレイ時間"), "sessions");
    modules.addItem(Ui("游戏存档", "Saves", "セーブ"), "saves");
    modules.addItem(Ui("时间和存档", "Both", "両方"), "both");
    scope.setObjectName("syncSelection");
    scope.addItem(Ui("全部作品", "All games", "全作品"), "all");
    scope.addItem(Ui("选中作品", "Selected games", "選択作品"), "games");
    scope.addItem(Ui("指定分类", "Collection", "分類"), "collection");
    scope.addItem(Ui("选中版本", "Selected edition", "選択版"), "edition");
    scope.addItem(Ui("安装实例", "Installation", "インストール"), "installation");
    scope.addItem(Ui("未同步作品", "Not synced", "未同期"), "unlinked");
    scope.addItem(Ui("已修改作品", "Changed", "変更済み"), "changed");
    const auto folders = Collections(file).List();
    if (const auto* list = std::get_if<CollectionList>(&folders))
    {
        for (const auto& group : *list)
        {
            collection.addItem(group.id == "favorites" ? QString(Ui("收藏夹", "Favorites", "お気に入り"))
                                                       : QString::fromStdString(group.name),
                               QString::fromStdString(group.id));
        }
    }
    QHBoxLayout bottom;
    QPushButton run(Ui("预览同步", "Preview sync", "同期を確認")), close(Ui("关闭", "Close", "閉じる"));
    run.setObjectName("primary");
    bottom.addWidget(&modules);
    bottom.addWidget(&scope);
    bottom.addWidget(&collection);
    bottom.addWidget(&instance, 1);
    bottom.addStretch();
    bottom.addWidget(&run);
    bottom.addWidget(&close);
    layout.addLayout(&bottom);
    const Sync service(file);
    Json targets, rows;
    const auto name = [&]
    {
        return target.currentText().toStdString();
    };
    const auto selected = [&]
    {
        std::set<std::string> ids;
        for (const auto& index : table.selectionModel()->selectedRows())
        {
            if (!table.isRowHidden(index.row()))
            {
                ids.insert(rows.at(index.row()).at("game_id").get<std::string>());
            }
        }
        return std::vector<std::string>(ids.begin(), ids.end());
    };
    const auto update = [&]
    {
        const auto mode = scope.currentData();
        const int current = table.currentRow();
        const bool valid =
            current >= 0 && current < static_cast<int>(rows.size()) && !table.isRowHidden(current);
        const bool chosen = valid && table.selectionModel()->isRowSelected(current, QModelIndex());
        collection.setVisible(mode == "collection");
        instance.setVisible(mode == "installation");
        routes.setEnabled(!selected().empty());
        link.setEnabled(chosen && table.selectionModel()->selectedRows().size() == 1 &&
                        targets.at(target.currentIndex()).at("options").at("direction") != "disabled");
        history.setEnabled(false);
        instance.clear();
        details.clear();
        if (valid)
        {
            const auto& row = rows.at(current);
            details.setText(QString(Ui("上次同步    游戏时间 %1    存档 %2\n远端作品 %3    版本 %4",
                                       "Last sync    Time %1    Saves %2\nRemote game %3    Edition %4",
                                       "最終同期    時間 %1    保存 %2\n同期先の作品 %3    版 %4"))
                                .arg(Detail(row.at("sessions")), Detail(row.at("saves")),
                                     Text(row.at("remote_game")), Text(row.at("remote_edition"))));
            const auto game = Library(file).Show(row.at("game_id"));
            if (const auto* data = std::get_if<Game>(&game))
            {
                for (const auto& edition : data->editions)
                {
                    if (row.at("edition_id") == edition.id)
                    {
                        for (const auto& local : edition.installations)
                        {
                            instance.addItem(QString::fromStdString(local.executable),
                                             QString::fromStdString(local.id));
                        }
                    }
                }
            }
            history.setEnabled(chosen && instance.count() > 0);
        }
        const bool usable = target.currentIndex() >= 0 &&
                            targets.at(target.currentIndex()).at("options").at("direction") != "disabled";
        run.setEnabled(usable && (mode != "games" || !selected().empty()) &&
                       (mode != "edition" || link.isEnabled()) &&
                       (mode != "installation" || (link.isEnabled() && instance.count())) &&
                       (mode != "collection" || collection.count()));
    };
    const auto filter = [&]
    {
        for (int i = 0; i < table.rowCount(); ++i)
        {
            table.setRowHidden(i, !(table.item(i, 0)->text() + " " + table.item(i, 1)->text())
                                       .contains(search.text(), Qt::CaseInsensitive));
        }
        update();
    };
    const auto display = [&]
    {
        const QSignalBlocker block(table);
        table.setRowCount(0);
        rows = Json::array();
        const auto index = target.currentIndex();
        check.setEnabled(index >= 0 && targets.at(index).at("options").at("direction") != "disabled" &&
                         targets.at(index).at("options").at("direction") != "upload");
        configure.setEnabled(index >= 0);
        unlink.setEnabled(index >= 0);
        if (index < 0)
        {
            status.setText(Ui("先添加一个私人同步目标。无需安装游戏。",
                              "Add a private target. No installation required.",
                              "専用の同期先を追加してください。インストール不要です。"));
            update();
            return;
        }
        const auto& remote = targets.at(index);
        const auto& last = remote.at("last_transfer");
        status.setText(
            Text(remote.at("url")) +
            QString(Ui("    待办 %1", "    Pending %1", "    保留 %1")).arg(remote.at("pending").size()) +
            (!last.is_null() && !last.at("ok").get<bool>() ? "    " + SyncFailureText(last) : QString()));
        if (remote.at("options").at("scope") != "both")
        {
            modules.setCurrentIndex(modules.findData(Text(remote.at("options").at("scope"))));
        }
        else if (!modules.isEnabled())
        {
            modules.setCurrentIndex(0);
        }
        modules.setEnabled(remote.at("options").at("scope") == "both");
        auto result = service.Status(name());
        if (const auto* error = std::get_if<Error>(&result))
        {
            status.setText(ErrorText(*error));
            update();
            return;
        }
        rows = std::get<Json>(std::move(result));
        table.setRowCount(static_cast<int>(rows.size()));
        int row = 0;
        for (const auto& item : rows)
        {
            int col = 0;
            for (const auto& text :
                 {Text(item.at("title")), Text(item.at("edition")),
                  QString(item.at("remote_game") == "" ? Ui("未关联", "Unlinked", "未連携")
                                                       : Ui("已关联", "Linked", "連携済み")),
                  Summary(item.at("sessions")), Summary(item.at("saves"))})
            {
                table.setItem(row, col++, new QTableWidgetItem(text));
            }
            ++row;
        }
        filter();
    };
    const auto reload = [&](QString prefer)
    {
        const QSignalBlocker block(target);
        target.clear();
        auto list = service.List();
        if (const auto* failure = std::get_if<Error>(&list))
        {
            display();
            status.setText(ErrorText(*failure));
            return;
        }
        targets = std::get<Json>(std::move(list));
        for (const auto& remote : targets)
        {
            target.addItem(Text(remote.at("name")));
        }
        target.setCurrentText(prefer);
        display();
    };
    QObject::connect(&close, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(&check, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         SyncRequest request;
                         request.remote = name();
                         request.expectedTarget = targets.at(target.currentIndex()).at("id");
                         request.modules = modules.currentData().toString().toStdString();
                         request.selection = "all";
                         request.checkOnly = true;
                         request.confirmed = true;
                         dialog.setEnabled(false);
                         RunAsync(
                             dialog,
                             [service, request]
                             {
                                 return service.Run(request);
                             },
                             [&](Result<Json> response)
                             {
                                 dialog.setEnabled(true);
                                 reload(target.currentText());
                                 if (const auto* error = std::get_if<Error>(&response))
                                 {
                                     status.setText(ErrorText(*error));
                                 }
                             });
                     });
    QObject::connect(&refresh, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         reload(target.currentText());
                     });
    QObject::connect(&target, &QComboBox::currentIndexChanged, &dialog, display);
    QObject::connect(&search, &QLineEdit::textChanged, &dialog, filter);
    QObject::connect(&table, &QTableWidget::itemSelectionChanged, &dialog, update);
    QObject::connect(&table, &QTableWidget::currentCellChanged, &dialog, update);
    QObject::connect(&scope, &QComboBox::currentIndexChanged, &dialog, update);
    QObject::connect(&add, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         reload(AddSyncTarget(dialog, service));
                     });
    QObject::connect(&configure, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         ConfigureSyncTarget(dialog, service, targets.at(target.currentIndex()));
                         reload(target.currentText());
                     });
    QObject::connect(
        &unlink, &QPushButton::clicked, &dialog,
        [&]
        {
            if (QMessageBox::question(&dialog, dialog.windowTitle(),
                                      Ui("解除本机关联并移除待办？远端文件会保留。",
                                         "Unlink and remove pending tasks? Remote files will remain.",
                                         "連携と保留タスクを削除しますか？同期先のファイルは残ります。"),
                                      QMessageBox::Yes | QMessageBox::Cancel,
                                      QMessageBox::Cancel) == QMessageBox::Yes)
            {
                const auto removed = service.Remove(name(), true);
                if (const auto* error = std::get_if<Error>(&removed))
                {
                    QMessageBox::warning(&dialog, dialog.windowTitle(), ErrorText(*error));
                }
                reload({});
            }
        });
    QObject::connect(&advanced, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         ManageSync(dialog, file, "", "", "", name());
                         reload(target.currentText());
                     });
    QObject::connect(&routes, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         EditSyncRoutes(dialog, file, selected(), name());
                         reload(target.currentText());
                     });
    QObject::connect(&history, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto& row = rows.at(table.currentRow());
                         ManageSync(dialog, file, instance.currentData().toString().toStdString(),
                                    row.at("edition_id"), row.at("game_id"), name());
                         reload(target.currentText());
                     });
    const auto preview = [&](SyncRequest request)
    {
        request.remote = name();
        request.modules = modules.currentData().toString().toStdString();
        request.expectedTarget = targets.at(target.currentIndex()).at("id");
        request.preview = true;
        dialog.setEnabled(false);
        status.setText(Ui("正在核对目标和作品身份…", "Checking identities…", "識別情報を確認中…"));
        RunAsync(
            dialog,
            [service, request]
            {
                return service.Run(request);
            },
            [&, request](Result<Json> result)
            {
                dialog.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status.setText(ErrorText(*error));
                    return;
                }
                const auto& plan = std::get<Json>(result);
                status.setText(Preview(plan));
                if (plan.at("items").empty())
                {
                    return;
                }
                QMessageBox prompt(QMessageBox::Question, dialog.windowTitle(),
                                   target.currentText() + " · " + modules.currentText() + "\n" +
                                       Preview(plan),
                                   QMessageBox::Yes | QMessageBox::Cancel, &dialog);
                prompt.setTextFormat(Qt::PlainText);
                prompt.setDefaultButton(QMessageBox::Cancel);
                prompt.setInformativeText(
                    QString(Ui(
                        "同步会传输作品身份。冲突作品可选中后核对身份。不会覆盖游戏目录。",
                        "Includes work identities. Select a conflict to review it. Game folders remain "
                        "unchanged.",
                        "作品の識別情報を含みます。競合は選択して確認できます。ゲームフォルダーは変更しません"
                        "。")) +
                    SyncMetadataNotice(plan));
                prompt.setDetailedText(PreviewDetails(plan, rows));
                if (prompt.exec() != QMessageBox::Yes)
                {
                    return;
                }
                auto apply = request;
                apply.preview = false;
                apply.confirmed = true;
                apply.expectedState = plan.at("sync_state");
                dialog.setEnabled(false);
                status.setText(Ui("同步中…", "Syncing…", "同期中…"));
                RunAsync(
                    dialog,
                    [service, apply]
                    {
                        return service.Run(apply);
                    },
                    [&](Result<Json> response)
                    {
                        dialog.setEnabled(true);
                        reload(target.currentText());
                        status.setText(std::holds_alternative<Error>(response)
                                           ? ErrorText(std::get<Error>(response))
                                           : Preview(std::get<Json>(response)));
                    });
            });
    };
    QObject::connect(&run, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         SyncRequest request;
                         const auto mode = scope.currentData().toString().toStdString();
                         if (mode == "games")
                         {
                             request.games = selected();
                         }
                         else if (mode == "collection")
                         {
                             request.collection = collection.currentData().toString().toStdString();
                         }
                         else if (mode == "edition")
                         {
                             request.edition = rows.at(table.currentRow()).at("edition_id");
                         }
                         else if (mode == "installation")
                         {
                             request.installation = instance.currentData().toString().toStdString();
                         }
                         else
                         {
                             request.selection = mode;
                         }
                         preview(request);
                     });
    QObject::connect(
        &link, &QPushButton::clicked, &dialog,
        [&]
        {
            SyncRequest request;
            request.edition = rows.at(table.currentRow()).at("edition_id");
            request.modules = modules.currentData().toString().toStdString();
            request.remote = name();
            request.preview = true;
            dialog.setEnabled(false);
            RunAsync(
                dialog,
                [service, request]
                {
                    return service.Run(request);
                },
                [&, request](Result<Json> result)
                {
                    dialog.setEnabled(true);
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        status.setText(ErrorText(*error));
                        return;
                    }
                    const auto& plan = std::get<Json>(result);
                    QStringList choices, ids;
                    if (plan.contains("remote_title") && plan.at("identity_match") != "new")
                    {
                        const auto id = Text(plan.at("remote_game"));
                        choices << Text(plan.at("remote_title")) + " · " + id;
                        ids << id;
                    }
                    if (plan.contains("candidates"))
                    {
                        for (const auto& candidate : plan.at("candidates"))
                        {
                            const auto id = Text(candidate.at("game_id"));
                            choices << Text(candidate.at("title")) + " · " + id;
                            ids << id;
                        }
                    }
                    if (!plan.contains("remote_title") || plan.at("identity_match") == "new")
                    {
                        choices << Ui("确认为独立作品", "Create separate game", "別作品として登録");
                        ids << "new";
                    }
                    bool ok = false;
                    const auto choice = QInputDialog::getItem(
                        &dialog, dialog.windowTitle(),
                        Ui("仅关联作品，不合并存档版本。也可直接输入远端作品 UUID。",
                           "Link work only. Saves stay separate. Or enter a remote UUID.",
                           "作品だけを連携。セーブは別のままです。同期先の UUID も入力できます。"),
                        choices, 0, true, &ok);
                    if (ok)
                    {
                        auto confirmed = request;
                        const int index = choices.indexOf(choice);
                        confirmed.remoteGame = (index < 0 ? choice.trimmed() : ids.at(index)).toStdString();
                        preview(confirmed);
                    }
                });
        });
    reload({});
    dialog.exec();
}
