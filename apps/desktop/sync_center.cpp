#include "application/collections.hpp"
#include "application/statistics.hpp"
#include "application/sync.hpp"
#include "async.hpp"
#include "sync.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"
#include <QListWidget>
#include <QSettings>

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>
#include <algorithm>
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

QString PreviewDetails(const Json& plan, const Json* rows)
{
    std::map<std::string, QString> names;
    if (rows)
    {
        for (const auto& row : *rows)
        {
            names.emplace(row.at("edition_id").get<std::string>(),
                          Text(row.at("title")) + " · " + Text(row.at("edition")));
        }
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
                           : names.contains(edition) ? name + "  →  " + Text(item.at("remote_title"))
                                                     : name;
        lines << title + " · " + (remote.isEmpty() ? QString(Ui("未关联", "Unlinked", "未連携")) : remote);
        lines << "    " + SyncRouteLabel(item);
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
    for (const auto& change : plan.at("changes"))
    {
        lines << Text(change.at("action")) + "    " + Text(change.at("ref"));
    }
    return lines.join("\n");
}

QString Preview(const Json& plan)
{
    int editions = 0, imported = 0, expired = 0, removed = 0;
    int sessionsUp = 0, sessionsDown = 0, savesUp = 0, savesDown = 0;
    int deletedUp = 0, deletedDown = 0;
    bool sessions = false, saves = false;
    std::set<std::string> restored;
    for (const auto& item : plan.at("items"))
    {
        if (!item.contains("range"))
        {
            continue;
        }
        ++editions;
        imported += item.at("identity_match") == "import";
        if (item.at("identity_match") == "restore")
        {
            restored.insert(item.at("game_id"));
        }
        // 作品策略会收窄用户选择。只列出实际参与的模块，避免把会话条数和快照份数相加。
        const auto& range = item.at("range");
        if (range.contains("sessions"))
        {
            sessions = true;
            const auto& counts = range.at("sessions");
            sessionsUp += counts.value("upload", 0);
            sessionsDown += counts.value("download", 0);
            deletedUp += counts.value("deleted_upload", 0);
            deletedDown += counts.value("deleted_download", 0);
        }
        if (range.contains("saves"))
        {
            saves = true;
            const auto& counts = range.at("saves");
            savesUp += counts.value("upload", 0);
            savesDown += counts.value("download", 0);
            expired += counts.value("expire", 0);
            removed += counts.value("delete", 0);
        }
    }
    auto summary = QString(Ui("%1 个版本", "%1 editions", "%1 版")).arg(editions);
    if (imported)
    {
        summary += QString(Ui("，新增 %1 个版本", ", %1 new in library", "、うち新規 %1 版")).arg(imported);
    }
    if (!plan.at("conflicts").empty())
    {
        summary += QString(Ui("，跳过冲突 %1 项", ", %1 conflicts skipped", "、競合 %1 件を除外"))
                       .arg(plan.at("conflicts").size());
    }
    if (sessions)
    {
        summary += QString(Ui("\n会话　上传 %1 条，下载 %2 条", "\nSessions   Upload %1, download %2",
                              "\n履歴　送信 %1 件、受信 %2 件"))
                       .arg(sessionsUp)
                       .arg(sessionsDown);
        if (deletedUp || deletedDown)
        {
            summary += QString(Ui("\n其中会话删除　上传 %1 条，下载 %2 条",
                                  "\nIncludes session deletions   Upload %1, download %2",
                                  "\nうち履歴の削除　送信 %1 件、受信 %2 件"))
                           .arg(deletedUp)
                           .arg(deletedDown);
        }
    }
    if (saves)
    {
        summary += QString(Ui("\n快照　上传 %1 份，下载 %2 份", "\nSnapshots   Upload %1, download %2",
                              "\n保存　送信 %1 件、受信 %2 件"))
                       .arg(savesUp)
                       .arg(savesDown);
    }
    if (expired || removed)
    {
        summary += QString(Ui("\n淘汰 %1 份，传播删除 %2 份", "\nExpire %1, propagate %2 deletions",
                              "\n期限切れ %1 件、削除通知 %2 件"))
                       .arg(expired)
                       .arg(removed);
    }
    if (!restored.empty())
    {
        summary += QString(Ui("\n恢复入库 %1 部作品，保留本机历史，不重新关联程序。",
                              "\nRestore %1 games with local history. Programs stay unlinked.",
                              "\n%1 作品を履歴とともに再登録します。プログラムは再連携しません。"))
                       .arg(restored.size());
    }
    if (saves && plan.contains("transfer"))
    {
        const auto& transfer = plan.at("transfer");
        summary += QString(Ui("\n新增 %1 个块（%2），复用 %3 个块。", "\n%1 new chunks (%2), %3 reused.",
                              "\n新規 %1 ブロック（%2）、再利用 %3。"))
                       .arg(transfer.at("uploaded_chunks").get<int>())
                       .arg(QLocale().formattedDataSize(transfer.at("upload_bytes").get<qint64>()))
                       .arg(transfer.at("reused_chunks").get<int>());
    }
    if (std::ranges::any_of(plan.at("items"),
                            [](const Json& item)
                            {
                                return item.value("fork", false);
                            }))
    {
        summary += Ui("\n保留分叉快照，请到时间线核对。", "\nForked snapshots kept. Check the timeline.",
                      "\n分岐した保存を保持します。タイムラインで確認してください。");
    }
    return summary;
}

QString SelectionLabel(const std::string& mode)
{
    if (mode == "games")
    {
        return Ui("选中作品", "Selected games", "選択作品");
    }
    if (mode == "collection")
    {
        return Ui("指定分类", "Collection", "分類");
    }
    if (mode == "edition")
    {
        return Ui("选中版本", "Selected edition", "選択版");
    }
    if (mode == "installation")
    {
        return Ui("安装实例", "Installation", "インストール");
    }
    if (mode == "unlinked")
    {
        return Ui("未同步作品", "Not synced", "未同期");
    }
    if (mode == "changed")
    {
        return Ui("已修改作品", "Changed", "変更済み");
    }
    return Ui("全部作品", "All games", "全作品");
}

QString ModuleLabel(const std::string& module)
{
    return module == "sessions" ? Ui("游戏时间", "Playtime", "プレイ時間")
           : module == "saves"  ? Ui("游戏存档", "Saves", "セーブ")
                                : Ui("时间和存档", "Both", "両方");
}
} // namespace

void AddSyncModules(QComboBox& modules)
{
    modules.setObjectName("syncModules");
    for (const auto* module : {"sessions", "saves", "both"})
    {
        modules.addItem(ModuleLabel(module), module);
    }
}

namespace
{
// 作品绑定不代表每个版本都已关联。远端追加版本、恢复入库和删除修订仍需逐项预览。
bool RoutinePlaytime(const Json& plan, const Json& rows)
{
    if (!plan.at("conflicts").empty() || plan.at("scope") != "sessions" ||
        (plan.contains("metadata_sources") && !plan.value("metadata_ready", false)))
    {
        return false;
    }
    std::map<std::string, const Json*> linked;
    for (const auto& row : rows)
    {
        if (row.at("remote_edition") != "" && !row.at("sessions").at("last_sync").is_null())
        {
            linked.emplace(row.at("edition_id"), &row);
        }
    }
    for (const auto& item : plan.at("items"))
    {
        if (!item.at("ok").get<bool>() || item.at("identity_match") != "binding" ||
            !item.at("range").contains("sessions") || item.at("range").contains("saves"))
        {
            return false;
        }
        const auto& counts = item.at("range").at("sessions");
        const auto match = linked.find(item.at("edition_id").get<std::string>());
        if (match == linked.end() || match->second->at("remote_game") != item.at("remote_game") ||
            match->second->at("remote_edition") != item.at("remote_edition") ||
            counts.value("deleted_upload", -1) != 0 || counts.value("deleted_download", -1) != 0)
        {
            return false;
        }
    }
    return true;
}

void RunSync(QDialog& dialog, QLabel& status, const Sync& service, SyncRequest request,
             std::function<void()> reload, const Json* rows, bool immediate)
{
    request.preview = true;
    dialog.setEnabled(false);
    status.setText(Ui("正在核对目标和作品身份…", "Checking identities…", "識別情報を確認中…"));
    RunAsync(
        dialog,
        [service, request]
        {
            return service.Run(request);
        },
        [&dialog, &status, service, request, reload, rows, immediate](const Result<Json>& result)
        {
            dialog.setEnabled(true);
            if (const auto* error = std::get_if<Error>(&result))
            {
                status.setText(ErrorText(*error));
                return;
            }
            const auto& plan = std::get<Json>(result);
            const auto& items = plan.at("items");
            if (plan.contains("candidates") && !plan.at("candidates").empty())
            {
                QStringList names;
                for (const auto& candidate : plan.at("candidates"))
                {
                    names << Text(candidate.at("title")) + " · " + Text(candidate.at("game_id")).left(8);
                }
                const auto hint =
                    request.installation.empty()
                        ? Ui("请先核对作品身份。", "Match the work first.", "先に作品を照合してください。")
                        : Ui("请检查目标，选择仅关联作品或新建独立作品，再预览。",
                             "Inspect the target, link a work or create a separate one, then preview again.",
                             "同期先を確認し、作品の連携または新規登録を選んでください。");
                status.setText(QString(hint) + "\n" + names.join("\n"));
                return;
            }
            const auto summary = Preview(plan);
            status.setText(summary);
            const bool routine =
                immediate && request.modules == "sessions" && rows && RoutinePlaytime(plan, *rows);
            if (!routine && !dialog.isWindow() && !dialog.isVisible())
            {
                // 切到别页后不弹出旧计划，回到同步页时必须重新核对目标与版本。
                const auto label =
                    Ui("同步需要确认，请返回同步中心重新预览", "Review sync again in Sync center",
                       "同期センターで再度確認してください");
                status.setText(QString(label) + "\n" + summary);
                Notify(*dialog.window(), label);
                return;
            }
            if (std::ranges::none_of(items,
                                     [](const Json& item)
                                     {
                                         return item.at("ok") == true;
                                     }))
            {
                if (!items.empty())
                {
                    QMessageBox conflicts(QMessageBox::Warning, dialog.windowTitle(), summary,
                                          QMessageBox::Close, &dialog);
                    conflicts.setDetailedText(PreviewDetails(plan, rows));
                    conflicts.exec();
                }
                return;
            }

            if (!routine)
            {
                const auto mode = !request.installation.empty() ? "installation"
                                  : !request.edition.empty()    ? "edition"
                                  : !request.games.empty()      ? "games"
                                  : !request.collection.empty() ? "collection"
                                                                : request.selection;
                auto title = Text(plan.at("remote")) + " · " + SelectionLabel(mode);
                if (items.size() == 1)
                {
                    const auto& item = items.front();
                    title += "\n" + Text(item.at("remote_title")) + " · " +
                             Text(item.at("edition_id")).left(8) + " · " + SyncRouteLabel(item);
                }
                else
                {
                    title += " · " + ModuleLabel(request.modules);
                }
                QMessageBox prompt(QMessageBox::Question, Ui("确认同步", "Confirm sync", "同期の確認"),
                                   title + "\n" + summary, QMessageBox::Yes | QMessageBox::Cancel, &dialog);
                prompt.setTextFormat(Qt::PlainText);
                prompt.setDefaultButton(QMessageBox::Cancel);
                const bool withSaves = std::ranges::any_of(items,
                                                           [](const Json& item)
                                                           {
                                                               return item.contains("range") &&
                                                                      item.at("range").contains("saves");
                                                           });
                const auto notice =
                    withSaves
                        ? Ui("同步会传输作品身份。下载的存档只进入时间线，不覆盖游戏目录。",
                             "Includes work identities. Downloads go to the timeline only. Game folders "
                             "stay unchanged.",
                             "作品の識別情報を含みます。受信した保存はタイムラインに追加され、ゲームフォル"
                             "ダーは変更されません。")
                        : Ui("同步会传输作品身份，不传输存档或游戏本体。",
                             "Includes work identities. No saves or game files will be transferred.",
                             "作品の識別情報を含みます。セーブと本体は転送しません。");
                prompt.setInformativeText(QString(notice) + SyncMetadataNotice(plan));
                prompt.setDetailedText(PreviewDetails(plan, rows));
                if (prompt.exec() != QMessageBox::Yes)
                {
                    status.setText(Ui("已取消，没有发布或导入数据。",
                                      "Cancelled. Nothing published or imported.",
                                      "中止しました。データは変更されません。"));
                    return;
                }
            }

            // 即使无需弹窗也绑定刚核对的计划，不能从控件重建范围或沿用另一个同名目标。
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
                [&dialog, &status, reload](const Result<Json>& response)
                {
                    dialog.setEnabled(true);
                    dialog.setProperty("changed", true);
                    reload();
                    if (!dialog.isWindow() && !dialog.isVisible())
                    {
                        Notify(*dialog.window(),
                               Ui("同步已结束，请在同步中心查看结果",
                                  "Sync finished. Check Sync center for details.",
                                  "同期が終了しました。同期センターで結果を確認してください。"));
                    }
                    status.setText(std::holds_alternative<Error>(response)
                                       ? ErrorText(std::get<Error>(response))
                                       : Preview(std::get<Json>(response)));
                });
        });
}

} // namespace

void PreviewSync(QDialog& dialog, QLabel& status, const Sync& service, SyncRequest request,
                 std::function<void()> reload, const Json* rows)
{
    RunSync(dialog, status, service, std::move(request), std::move(reload), rows, false);
}

namespace
{
// 对话框和主窗口页面共用同一个控制器。面板先于子控件构造，异步回调只持有本页状态。
class SyncPanel final : public TaskDialog
{
    const std::filesystem::path file;
    Sync service;
    QVBoxLayout layout;
    QHBoxLayout header;
    QWidget dataPanel, panel;
    QComboBox target, scope, collection, instance, provider;
    QPushButton test, logs, personal;
    QListWidget recentRuns;
    QLabel connection;
    std::set<std::string> initialGames;
    QPushButton add;
    QPushButton configure;
    QPushButton unlink;
    QPushButton advanced;
    QLabel status, details;
    QHBoxLayout contents;
    QCheckBox time;
    QCheckBox saves;
    QLabel hint;
    QVBoxLayout expanded;
    QHBoxLayout filters;
    QLineEdit search;
    QPushButton refresh;
    QPushButton check;
    QTableWidget table;
    QHBoxLayout actions;
    QPushButton routes;
    QPushButton link;
    QPushButton history;
    QHBoxLayout bottom;
    QPushButton toggle;
    QPushButton review;
    QPushButton run;
    QPushButton close;
    Json targets, rows;
    QString activeTarget;
    bool ready = false;
    auto modules() -> std::string
    {
        if (time.isChecked())
        {
            return saves.isChecked() ? "both" : "sessions";
        }
        return saves.isChecked() ? "saves" : "";
    }

    auto name()
    {
        return target.currentText().toStdString();
    }

    auto selected()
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
    }

    auto needsRow()
    {
        const auto mode = scope.currentData();
        return mode == "games" || mode == "edition" || mode == "installation";
    }

    void UpdateControls()
    {
        const auto mode = scope.currentData();
        const int current = table.currentRow();
        const bool valid =
            current >= 0 && current < static_cast<int>(rows.size()) && !table.isRowHidden(current);
        const bool chosen = valid && table.selectionModel()->isRowSelected(current, QModelIndex());
        collection.setVisible(mode == "collection");
        const bool hasTarget = target.currentIndex() >= 0;
        provider.setVisible(!hasTarget);
        logs.setVisible(hasTarget);
        test.setVisible(hasTarget);
        connection.setVisible(hasTarget);
        advanced.setVisible(hasTarget);
        recentRuns.setVisible(hasTarget && logs.isChecked());
        dataPanel.setVisible(hasTarget);
        const bool standard = hasTarget && targets.at(target.currentIndex()).at("kind") != "git";
        personal.setVisible(standard);
        personal.setEnabled(ready);
        history.setText(standard ? Ui("存档、冲突与本体", "Saves and game files", "セーブ・競合・本体")
                                 : Ui("存档与分叉", "Save forks", "セーブ分岐"));
        target.setVisible(hasTarget);
        configure.setVisible(hasTarget);
        toggle.setVisible(hasTarget);
        review.setVisible(hasTarget);
        run.setVisible(hasTarget);
        const bool usable = ready && !modules().empty();
        toggle.setEnabled(hasTarget && !needsRow());
        scope.setEnabled(hasTarget);
        routes.setEnabled(!selected().empty());
        check.setEnabled(usable &&
                         targets.at(target.currentIndex()).at("options").at("direction") != "upload");
        link.setEnabled(usable && chosen && table.selectionModel()->selectedRows().size() == 1);
        history.setEnabled(false);
        const auto previous = instance.currentData();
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
            if (const auto* work = std::get_if<Game>(&game))
            {
                for (const auto& edition : work->editions)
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
            instance.setCurrentIndex(qMax(0, instance.findData(previous)));
            history.setEnabled(!modules().empty() && chosen && instance.count() > 0);
        }
        // 进入存档窗口之前，不能替有多个安装实例的玩家默选一个隐藏的路径。
        instance.setVisible(mode == "installation" || instance.count() > 1);
        const bool allowed = usable && (mode != "games" || !selected().empty()) &&
                             (mode != "edition" || link.isEnabled()) &&
                             (mode != "installation" || (link.isEnabled() && instance.count())) &&
                             (mode != "collection" || collection.count());
        run.setEnabled(allowed);
        review.setEnabled(allowed);
        hint.setVisible(hasTarget);
        hint.setText(
            !ready              ? Ui("目标不可用，请检查同步策略或刷新状态。",
                                     "Target unavailable. Check settings or refresh.",
                                     "同期設定を確認するか更新してください。")
            : modules().empty() ? Ui("请至少选择一项同步内容。", "Choose at least one data type.",
                                     "同期する内容を選択してください。")
            : saves.isChecked()
                ? Ui("同步前确认快照计划。下载只进入时间线，不覆盖游戏目录。",
                     "Review snapshots before syncing. Downloads go to the timeline only.",
                     "同期前に確認します。受信したセーブはタイムラインにのみ追加します。")
                : Ui("仅传输游戏时间与作品身份。首次关联、补全资料或删除会话前会请求确认。",
                     "Playtime and identities only. New links, metadata downloads and deletions need "
                     "confirmation.",
                     "時間と作品の識別情報のみ。初回連携、資料補完や履歴の削除は確認します。"));
    }

    void filter()
    {
        for (int i = 0; i < table.rowCount(); ++i)
        {
            table.setRowHidden(i, !(table.item(i, 0)->text() + " " + table.item(i, 1)->text())
                                       .contains(search.text(), Qt::CaseInsensitive));
        }
        UpdateControls();
    }

    void populate()
    {
        if (table.rowCount() > 0)
        {
            return;
        }
        const QSignalBlocker block(table);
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
    }

    void display()
    {
        const QSignalBlocker block(table);
        table.setRowCount(0);
        rows = Json::array();
        const auto index = target.currentIndex();
        ready = false;
        time.setEnabled(false);
        saves.setEnabled(false);
        configure.setEnabled(index >= 0);
        unlink.setEnabled(index >= 0);
        if (index < 0)
        {
            activeTarget.clear();
            time.setChecked(false);
            saves.setChecked(false);
            scope.setCurrentIndex(0);
            toggle.setChecked(false);
            status.setText(Ui("先添加一个私人同步目标。无需安装游戏。",
                              "Add a private target. No installation required.",
                              "専用の同期先を追加してください。インストール不要です。"));
            UpdateControls();
            return;
        }
        const auto& remote = targets.at(index);
        connection.setText(Text(remote.at("kind")).toUpper() + "   ·   " +
                           Ui("尚未测试连接", "Connection not tested", "接続未確認"));
        if (logs.isChecked())
        {
            LoadHistory();
        }
        const auto& last = remote.at("last_transfer");
        const auto recent = last.is_null()
                                ? QString()
                                : QString(Ui("    最近传输 %1", "    Last transfer %1", "    前回の転送 %1"))
                                      .arg(QDateTime::fromSecsSinceEpoch(last.at("finished_at").get<qint64>())
                                               .toString("yyyy-MM-dd HH:mm"));
        status.setText(
            Text(remote.at("url")) + recent +
            QString(Ui("    待办 %1", "    Pending %1", "    保留 %1")).arg(remote.at("pending").size()) +
            (!last.is_null() && !last.at("ok").get<bool>() ? "    " + SyncFailureText(last) : QString()));
        const auto& policy = remote.at("options");
        const auto key = Text(remote.at("id")) + "/" + Text(policy.at("scope"));
        // 同名目标也可能已经被替换。换目标或策略范围后不沿用上一个目标的存档选择。
        if (activeTarget != key)
        {
            activeTarget = key;
            QSettings preferences(PathText(file.parent_path() / "desktop.ini"), QSettings::IniFormat);
            const auto choice =
                preferences.value("sync/modules/" + key, policy.at("scope") == "saves" ? "saves" : "sessions")
                    .toString();
            time.setChecked(policy.at("scope") != "saves" && (choice == "sessions" || choice == "both"));
            saves.setChecked(policy.at("scope") != "sessions" && (choice == "saves" || choice == "both"));
        }
        auto result = service.Status(name());
        if (const auto* error = std::get_if<Error>(&result))
        {
            status.setText(ErrorText(*error));
            UpdateControls();
            return;
        }
        ready = policy.at("direction") != "disabled";
        time.setEnabled(ready && policy.at("scope") != "saves");
        saves.setEnabled(ready && policy.at("scope") != "sessions");
        rows = std::get<Json>(std::move(result));
        if (toggle.isChecked())
        {
            populate();
        }
        filter();
        if (!initialGames.empty())
        {
            ApplySelection();
        }
    }

    void LoadHistory()
    {
        recentRuns.clear();
        if (!logs.isChecked() || target.currentIndex() < 0)
        {
            return;
        }
        YearFilter query;
        query.year = QDate::currentDate().year();
        query.offsetMinutes = QDateTime::currentDateTime().offsetFromUtc() / 60;
        const auto report = TransferReport(Library(file), query, name());
        if (const auto* error = std::get_if<Error>(&report))
        {
            recentRuns.addItem(ErrorText(*error));
            return;
        }
        for (const auto& entry : std::get<Json>(report).at("targets"))
        {
            const auto& days = entry.at("days");
            for (auto day = days.rbegin(); day != days.rend(); ++day)
            {
                recentRuns.addItem(QString(Ui("%1    操作 %2    失败 %3    重试 %4",
                                              "%1    Runs %2    Failed %3    Retries %4",
                                              "%1    操作 %2    失敗 %3    再試行 %4"))
                                       .arg(QString::fromStdString(day.key()))
                                       .arg(day->at("operations").get<qint64>())
                                       .arg(day->at("failures").get<qint64>())
                                       .arg(day->at("retries").get<qint64>()));
            }
        }
        if (recentRuns.count() == 0)
        {
            recentRuns.addItem(
                Ui("今年暂无可见传输记录", "No visible transfers this year", "今年の転送履歴はありません"));
        }
    }

    void ApplySelection()
    {
        search.clear();
        scope.setCurrentIndex(scope.findData("games"));
        toggle.setChecked(true);
        QItemSelection ranges;
        for (int i = 0; i < table.rowCount(); ++i)
        {
            if (initialGames.contains(rows.at(i).at("game_id").get<std::string>()))
            {
                ranges.select(table.model()->index(i, 0), table.model()->index(i, table.columnCount() - 1));
            }
        }
        table.selectionModel()->select(ranges, QItemSelectionModel::ClearAndSelect);
        initialGames.clear();
        // 取消选择或者没有匹配行时禁止执行，不能降级成全库同步。
        UpdateControls();
        if (!ranges.isEmpty())
        {
            table.scrollTo(ranges.first().topLeft());
        }
    }

    void reload(QString prefer)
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
    }

    auto selection()
    {
        SyncRequest request;
        request.remote = name();
        request.modules = modules();
        request.expectedTarget = targets.at(target.currentIndex()).at("id");
        request.expectedPolicy = targets.at(target.currentIndex()).at("policy_state");
        return request;
    }

    void preview(const SyncRequest& request, bool immediate = false)
    {
        RunSync(
            *this, status, service, request,
            [this]
            {
                reload(target.currentText());
            },
            &rows, immediate);
    }

    void submit(bool immediate)
    {
        auto request = selection();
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
        preview(request, immediate);
    }

  public:
    void SelectGames(const std::vector<std::string>& ids)
    {
        initialGames = std::set<std::string>(ids.begin(), ids.end());
        if (target.currentIndex() >= 0)
        {
            ApplySelection();
        }
    }
    SyncPanel(QWidget& parent, const std::filesystem::path& database, bool embedded)
        : TaskDialog(&parent), file(database), service(database)
    {
        if (embedded)
        {
            setWindowFlags(Qt::Widget);
        }
        setObjectName("syncCenter");
        setWindowTitle(Ui("同步中心", "Sync center", "同期センター"));
        resize(790, 300);
        setLayout(&layout);
        layout.setContentsMargins(20, 18, 20, 18);
        layout.setSpacing(12);

        target.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        auto* heading = new QLabel(windowTitle());
        heading->setObjectName("heading");
        layout.addWidget(heading);
        target.setAccessibleName(Ui("同步目标", "Sync target", "同期先"));
        target.setObjectName("syncTarget");
        add.setText(Ui("添加同步服务", "Add service", "同期先を追加"));
        configure.setText(Ui("同步策略", "Settings", "同期設定"));
        unlink.setText(Ui("解除关联", "Unlink", "連携解除"));
        advanced.setText(Ui("恢复与导入", "Restore and import", "復元・取り込み"));
        SyncProviders(provider);
        provider.setObjectName("syncProvider");
        provider.setAccessibleName(Ui("选择同步服务", "Choose provider", "サービスを選択"));
        provider.setCurrentIndex(provider.findText("GitHub"));
        header.addWidget(&provider, 1);
        header.addWidget(&target, 1);
        header.addWidget(&add);
        header.addWidget(&configure);
        header.addWidget(&advanced);
        layout.addLayout(&header);
        for (auto* label : {&status, &details})
        {
            label->setTextFormat(Qt::PlainText);
            label->setWordWrap(true);
            label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        }
        auto* state = new QHBoxLayout;
        connection.setObjectName("caption");
        connection.setTextFormat(Qt::PlainText);
        state->addWidget(&connection, 1);
        test.setText(Ui("测试连接", "Test connection", "接続テスト"));
        test.setObjectName("probeTarget");
        state->addWidget(&test);
        layout.addLayout(state);
        layout.addWidget(&status);
        dataPanel.setLayout(&contents);
        contents.setContentsMargins(0, 0, 0, 0);
        time.setText(ModuleLabel("sessions"));
        saves.setText(ModuleLabel("saves"));
        for (auto* box : {&time, &saves})
        {
            box->setToolTip(Ui("要开启受限的内容，请先修改同步策略。",
                               "Change Settings to enable a restricted data type.",
                               "無効な項目は同期設定で変更できます。"));
        }
        time.setObjectName("syncPlaytime");
        saves.setObjectName("syncSaves");
        contents.addWidget(&time);
        contents.addWidget(&saves);
        // 独立的资料预览不能混入普通时间同步。Git 不提供这些内容，也不能显示可执行入口。
        personal.setObjectName("syncPersonal");
        personal.setText(Ui("资料与截图…", "Metadata and screenshots…", "作品情報・画像…"));
        contents.addWidget(&personal);
        connect(&personal, &QPushButton::clicked, this,
                [this]
                {
                    const auto index = target.currentIndex();
                    if (!ready || index < 0 || targets.at(index).at("kind") == "git")
                    {
                        return;
                    }
                    const auto edition =
                        table.currentRow() >= 0 && table.selectionModel()->selectedRows().size() == 1
                            ? rows.at(table.currentRow()).at("edition_id").get<std::string>()
                            : std::string();
                    const auto remote = target.currentText();
                    const bool canList = targets.at(index).at("options").at("direction") != "upload";
                    SyncLibrary(*this, file, remote.toStdString(), edition, canList);
                    setProperty("changed", true);
                    reload(remote);
                });
        contents.addStretch();
        contents.addWidget(new QLabel(Ui("作品范围", "Scope", "対象")));
        scope.setAccessibleName(Ui("作品范围", "Scope", "対象"));
        contents.addWidget(&scope);
        collection.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        contents.addWidget(&collection, 1);
        layout.addWidget(&dataPanel);

        hint.setWordWrap(true);
        hint.setObjectName("caption");
        layout.addWidget(&hint);
        panel.setLayout(&expanded);
        expanded.setContentsMargins(0, 0, 0, 0);
        layout.addWidget(&panel, 1);
        search.setPlaceholderText(Ui("筛选作品或版本", "Filter game or edition", "作品・版で検索"));
        refresh.setText(Ui("刷新状态", "Refresh", "更新"));
        filters.addWidget(&search, 1);
        filters.addWidget(&refresh);
        check.setText(Ui("检查待下载", "Check incoming", "受信を確認"));
        filters.addWidget(&check);
        expanded.addLayout(&filters);
        table.setObjectName("syncStateTable");
        table.setColumnCount(5);
        table.setHorizontalHeaderLabels(
            {Ui("作品", "Game", "作品"), Ui("版本", "Edition", "版"), Ui("身份", "Identity", "識別"),
             Ui("游戏时间", "Playtime", "プレイ時間"), Ui("游戏存档", "Saves", "セーブ")});
        table.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        table.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        table.verticalHeader()->hide();
        table.setEditTriggers(QAbstractItemView::NoEditTriggers);
        table.setSelectionBehavior(QAbstractItemView::SelectRows);
        table.setSelectionMode(QAbstractItemView::ExtendedSelection);
        table.setAlternatingRowColors(true);
        expanded.addWidget(&table, 1);
        expanded.addWidget(&details);
        instance.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        instance.setAccessibleName(SelectionLabel("installation"));
        expanded.addWidget(&instance);
        routes.setText(Ui("作品策略", "Game policy", "作品設定"));
        link.setText(Ui("核对身份", "Match identity", "識別を確認"));
        actions.addWidget(&routes);
        actions.addWidget(&link);
        actions.addWidget(&history);
        actions.addStretch();
        actions.addWidget(&unlink);
        expanded.addLayout(&actions);
        expanded.addWidget(new QLabel(Ui("↑ 待上传   ↓ 待下载   — 未检查",
                                         "↑ Upload   ↓ Download   — Unknown", "↑ 送信   ↓ 受信   — 未確認")));
        panel.hide();
        scope.setObjectName("syncSelection");
        for (const auto* mode :
             {"all", "games", "collection", "edition", "installation", "unlinked", "changed"})
        {
            scope.addItem(SelectionLabel(mode), mode);
        }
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
        toggle.setText(Ui("作品与版本明细", "Games and editions", "作品と版の詳細"));
        review.setText(Ui("预览同步", "Preview sync", "同期を確認"));
        run.setText(Ui("立即同步", "Sync now", "今すぐ同期"));
        close.setText(Ui("关闭", "Close", "閉じる"));
        toggle.setObjectName("syncDetails");
        toggle.setCheckable(true);
        review.setObjectName("previewSync");
        run.setObjectName("primary");
        logs.setText(Ui("同步历史", "History", "同期履歴"));
        logs.setObjectName("syncHistory");
        logs.setCheckable(true);
        recentRuns.setMinimumHeight(100);
        recentRuns.hide();
        layout.addWidget(&recentRuns);
        bottom.addWidget(&logs);
        bottom.addWidget(&toggle);
        bottom.addStretch();
        bottom.addWidget(&review);
        bottom.addWidget(&run);
        bottom.addWidget(&close);
        layout.addLayout(&bottom);
        if (embedded)
        {
            layout.addStretch(1);
            close.hide();
        }
        connect(&logs, &QPushButton::toggled, this,
                [this](bool show)
                {
                    recentRuns.setVisible(show);
                    LoadHistory();
                });
        connect(&test, &QPushButton::clicked, this,
                [this]
                {
                    const auto remote = name();
                    setEnabled(false);
                    connection.setText(Ui("正在读取远端…", "Checking remote…", "接続確認中…"));
                    RunAsync(
                        *this,
                        [service = service, remote]
                        {
                            return service.Inspect(remote);
                        },
                        [this](const Result<Json>& result)
                        {
                            setEnabled(true);
                            if (const auto* error = std::get_if<Error>(&result))
                            {
                                connection.setText(Ui("连接失败", "Connection failed", "接続失敗"));
                                status.setText(ErrorText(*error));
                            }
                            else
                            {
                                display();
                                connection.setText(Ui("连接成功 · 只读检查", "Connected · read check",
                                                      "接続成功・読取確認"));
                            }
                        });
                });

        // 只在展开时为每个版本建立表格项。快速同步仍用原始状态核对绑定。

        QObject::connect(
            &toggle, &QPushButton::toggled, this,
            [this](bool show)
            {
                if (show)
                {
                    populate();
                    filter();
                }
                panel.setVisible(show);
                toggle.setText(show ? Ui("收起明细", "Hide details", "詳細を閉じる")
                                    : Ui("作品与版本明细", "Games and editions", "作品と版の詳細"));
                if (!isWindow())
                {
                    return;
                }
                layout.activate();
                const QSize preferred(show ? qMax(width(), 970) : width(), show ? 640 : sizeHint().height());
                resize(preferred.boundedTo(screen()->availableGeometry().size() - QSize(32, 64)));
            });
        for (auto* option : {&time, &saves})
        {
            connect(
                option, &QCheckBox::clicked, this,
                [this]
                {
                    QSettings preferences(PathText(file.parent_path() / "desktop.ini"), QSettings::IniFormat);
                    preferences.setValue("sync/modules/" + activeTarget, QString::fromStdString(modules()));
                });
        }
        QObject::connect(&time, &QCheckBox::clicked, this,
                         [this]
                         {
                             UpdateControls();
                         });
        QObject::connect(&saves, &QCheckBox::clicked, this,
                         [this]
                         {
                             UpdateControls();
                         });
        QObject::connect(&close, &QPushButton::clicked, this, &QDialog::accept);
        QObject::connect(&check, &QPushButton::clicked, this,
                         [this]
                         {
                             SyncRequest request;
                             request.remote = name();
                             request.expectedTarget = targets.at(target.currentIndex()).at("id");
                             request.modules = modules();
                             request.selection = "all";
                             request.checkOnly = true;
                             request.confirmed = true;
                             setEnabled(false);
                             RunAsync(
                                 *this,
                                 [service = service, request]
                                 {
                                     return service.Run(request);
                                 },
                                 [this](Result<Json> response)
                                 {
                                     setEnabled(true);
                                     reload(target.currentText());
                                     if (const auto* error = std::get_if<Error>(&response))
                                     {
                                         status.setText(ErrorText(*error));
                                     }
                                 });
                         });
        QObject::connect(&refresh, &QPushButton::clicked, this,
                         [this]
                         {
                             reload(target.currentText());
                         });
        QObject::connect(&target, &QComboBox::currentIndexChanged, this,
                         [this]
                         {
                             display();
                         });
        QObject::connect(&search, &QLineEdit::textChanged, this,
                         [this]
                         {
                             filter();
                         });
        QObject::connect(&table, &QTableWidget::itemSelectionChanged, this,
                         [this]
                         {
                             UpdateControls();
                         });
        QObject::connect(&table, &QTableWidget::currentCellChanged, this,
                         [this]
                         {
                             UpdateControls();
                         });
        QObject::connect(&scope, &QComboBox::currentIndexChanged, this,
                         [this]
                         {
                             if (needsRow())
                             {
                                 toggle.setChecked(true);
                             }
                             UpdateControls();
                         });
        QObject::connect(&add, &QPushButton::clicked, this,
                         [this]
                         {
                             const auto created =
                                 AddSyncTarget(*this, service, target.count() ? 0 : provider.currentIndex());
                             if (!created.isEmpty())
                             {
                                 reload(created);
                             }
                         });
        QObject::connect(&configure, &QPushButton::clicked, this,
                         [this]
                         {
                             ConfigureSyncTarget(*this, service, targets.at(target.currentIndex()));
                             reload(target.currentText());
                         });
        QObject::connect(
            &unlink, &QPushButton::clicked, this,
            [this]
            {
                if (QMessageBox::question(this, windowTitle(),
                                          Ui("解除本机关联并移除待办？远端文件会保留。",
                                             "Unlink and remove pending tasks? Remote files will remain.",
                                             "連携と保留タスクを削除しますか？同期先のファイルは残ります。"),
                                          QMessageBox::Yes | QMessageBox::Cancel,
                                          QMessageBox::Cancel) == QMessageBox::Yes)
                {
                    const auto removed = service.Remove(name(), true);
                    if (const auto* error = std::get_if<Error>(&removed))
                    {
                        QMessageBox::warning(this, windowTitle(), ErrorText(*error));
                    }
                    reload({});
                }
            });
        QObject::connect(&advanced, &QPushButton::clicked, this,
                         [this]
                         {
                             setProperty("changed", true);
                             ManageSync(*this, file, "", "", "", name());
                             reload(target.currentText());
                         });
        QObject::connect(&routes, &QPushButton::clicked, this,
                         [this]
                         {
                             EditSyncRoutes(*this, file, selected(), name());
                             reload(target.currentText());
                         });
        QObject::connect(&history, &QPushButton::clicked, this,
                         [this]
                         {
                             const auto& row = rows.at(table.currentRow());
                             setProperty("changed", true);
                             ManageSync(*this, file, instance.currentData().toString().toStdString(),
                                        row.at("edition_id"), row.at("game_id"), name(), modules());
                             reload(target.currentText());
                         });

        QObject::connect(&run, &QPushButton::clicked, this,
                         [this]
                         {
                             submit(true);
                         });
        QObject::connect(&review, &QPushButton::clicked, this,
                         [this]
                         {
                             submit(false);
                         });
        QObject::connect(
            &link, &QPushButton::clicked, this,
            [this]
            {
                auto request = selection();
                request.edition = rows.at(table.currentRow()).at("edition_id");
                request.preview = true;
                setEnabled(false);
                RunAsync(
                    *this,
                    [service = service, request]
                    {
                        return service.Run(request);
                    },
                    [this, request](Result<Json> result)
                    {
                        setEnabled(true);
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
                            this, windowTitle(),
                            Ui("仅关联作品，不合并存档版本。也可直接输入远端作品 UUID。",
                               "Link work only. Saves stay separate. Or enter a remote UUID.",
                               "作品だけを連携。セーブは別のままです。同期先の UUID も入力できます。"),
                            choices, 0, true, &ok);
                        if (ok)
                        {
                            auto confirmed = request;
                            const int index = choices.indexOf(choice);
                            confirmed.remoteGame =
                                (index < 0 ? choice.trimmed() : ids.at(index)).toStdString();
                            preview(confirmed);
                        }
                    });
            });
        reload({});

        if (!embedded)
        {
            resize(QSize(width(), sizeHint().height())
                       .boundedTo(parent.screen()->availableGeometry().size() - QSize(32, 64)));
        }
    }
};
} // namespace
void SelectSyncGames(QWidget& page, const std::vector<std::string>& games)
{
    static_cast<SyncPanel&>(page).SelectGames(games);
}

QWidget* CreateSyncPage(QWidget& parent, const std::filesystem::path& file)
{
    return new SyncPanel(parent, file, true);
}
void SyncCenter(QWidget& parent, const std::filesystem::path& file)
{
    SyncPanel dialog(parent, file, false);
    dialog.exec();
}
