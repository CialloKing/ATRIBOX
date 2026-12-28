#include "components/widgets.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include "application/sessions.hpp"
#include "application/worker.hpp"
#include "async.hpp"
#include "history.hpp"
#include "removal.hpp"

#include <QComboBox>
#include <QDialog>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

#ifdef Q_OS_WIN
#include "login.hpp"
#endif

using namespace atri;
namespace
{
QString State(const Session& session)
{
    return session.state == "interrupted" ? Ui("中断", "Interrupted", "中断")
           : session.state == "running"   ? Ui("计时中", "Running", "計測中")
                                          : Ui("已结束", "Ended", "終了");
}
} // namespace

void LibraryWindow::ShowSessions()
{
    if (!Current())
    {
        return;
    }
    const auto game = *Current();
    Playtime time(library_.File());
    Sessions rows;

    QDialog dialog(this);
    dialog.setWindowTitle(Ui("游玩记录 · ", "Play history · ", "プレイ履歴 · ") +
                          QString::fromStdString(game.title));
    dialog.resize(836, 520);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
#ifdef Q_OS_WIN
    auto revision = game.revision;
    const auto installation = programs_->currentData().toString().toStdString();
    auto* controls = new QHBoxLayout;
    QLabel status;
    QPushButton start(Ui("持续监听", "Monitor", "常時監視")),
        stop(Ui("停止后台", "Stop monitor", "監視を停止")), refresh(Ui("刷新计时", "Refresh", "更新"));
    const auto monitor = LoginShortcut::ForProfile(directory_, LoginTarget::Monitor);
    start.setToolTip(Ui("立即开启，登录 Windows 时自动恢复", "Start now and resume at Windows sign-in",
                        "すぐに開始し、Windows ログオン時に再開"));
    controls->addWidget(&status, 1);
    controls->addWidget(&start);
    controls->addWidget(&stop);
    controls->addWidget(&refresh);
    layout->addLayout(controls);
    QLabel programs;
    programs.setTextFormat(Qt::PlainText);
    programs.setTextInteractionFlags(Qt::TextSelectableByMouse);
    programs.setWordWrap(true);
    layout->addWidget(&programs);
    auto* tracking = new QHBoxLayout;
    QPushButton select(Ui("选择实际游戏程序…", "Choose game processes…", "ゲーム本体を指定…")),
        reset(Ui("恢复默认", "Reset", "初期化"));
    tracking->addWidget(&select);
    tracking->addWidget(&reset);
    tracking->addStretch();
    layout->addLayout(tracking);
    reset.setEnabled(!installation.empty());
    select.setEnabled(!installation.empty());
#endif
    QLabel summary;
    SetRole(summary, desktop::TextRole::Title);
    layout->addWidget(&summary);
    QTableWidget table(0, 5);
    table.setHorizontalHeaderLabels(QStringList()
                                    << Ui("版本", "Edition", "バージョン") << Ui("开始", "Start", "開始")
                                    << Ui("最近计时点", "Last checkpoint", "最終記録")
                                    << Ui("游玩时长", "Playtime", "時間") << Ui("状态", "Status", "状態"));
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSelectionMode(QAbstractItemView::SingleSelection);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.setShowGrid(false);
    table.verticalHeader()->hide();
    table.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table.setColumnWidth(1, 192);
    table.setColumnWidth(2, 192);
    layout->addWidget(&table, 1);
    auto* actions = new QHBoxLayout;
    QPushButton edit(Ui("修正时长", "Edit time", "時間の訂正")),
        remove(Ui("移除会话", "Remove session", "記録を削除")), close(Ui("关闭", "Close", "閉じる"));
    SetRole(remove, desktop::ButtonRole::Destructive);
    actions->addWidget(&edit);
    actions->addWidget(&remove);
    actions->addStretch();
    actions->addWidget(&close);
    layout->addLayout(actions);
    const auto selection = [&]
    {
        const auto row = table.currentRow();
        const auto canEdit = row >= 0 && row < static_cast<int>(rows.size()) && rows[row].state != "running";
        edit.setEnabled(canEdit);
        remove.setEnabled(canEdit);
    };
    const auto reload = [&]
    {
        auto result = time.List(game.id);
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        rows = std::get<Sessions>(std::move(result));
        table.setRowCount(0);
        table.setRowCount(static_cast<int>(rows.size()));
        std::int64_t total = 0;
        for (int index = 0; index < table.rowCount(); ++index)
        {
            const auto& row = rows[index];
            total += row.seconds;
            const auto item = std::ranges::find(game.editions, row.edition_id, &Edition::id);
            const auto name = item == game.editions.end() ? row.edition_id : item->name;
            const auto values = QStringList() << QString::fromStdString(name) << history::Time(row.started_at)
                                              << history::Time(row.checked_at)
                                              << history::Duration(row.seconds) << State(row);
            for (int col = 0; col < table.columnCount(); ++col)
            {
                table.setItem(index, col, new QTableWidgetItem(values[col]));
            }
        }
        summary.setText(QString(Ui("%1 次游玩   ·   %2", "%1 sessions   ·   %2", "%1 回   ·   %2"))
                            .arg(rows.size())
                            .arg(history::Duration(total)));
        selection();
    };
#ifdef Q_OS_WIN
    const auto showPrograms = [&](const Result<Targets>& result)
    {
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        QStringList names;
        for (const auto& target : std::get<Targets>(result))
        {
            if (target.installation_id == installation)
            {
                names << QString::fromStdString(target.executable);
            }
        }
        programs.setText(names.empty()
                             ? Ui("请先选择一个安装实例", "Select an installation first",
                                  "インストール先を選択してください")
                             : Ui("计时程序\n", "Tracked programs\n", "計測プログラム\n") + names.join("\n"));
    };
    const auto change = [&](const std::vector<std::filesystem::path>& paths)
    {
        showPrograms(time.SetPrograms(game.id, installation, paths, revision));
        const auto updated = library_.Show(game.id);
        if (const auto* next = std::get_if<Game>(&updated))
        {
            revision = next->revision;
        }
    };
    const auto control = [&](WorkerAction action)
    {
        start.setEnabled(false);
        stop.setEnabled(false);
        refresh.setEnabled(false);
        status.setText(Ui("正在检查后台…", "Checking service…", "確認中…"));
        RunAsync(
            dialog,
            [file = library_.File(), action, monitor]
            {
                return ChangeMonitoring(file, monitor, action);
            },
            [&, action](const Result<WorkerStatus>& result)
            {
                refresh.setEnabled(true);
                const auto state = monitor.State();
                const bool resume = StartsAtLogin(state);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status.setText(ErrorText(*error));
                    start.setEnabled(true);
                    stop.setEnabled(true);
                    return;
                }
                const auto& worker = std::get<WorkerStatus>(result);
                const auto active = worker.pid != 0 && action != WorkerAction::Stop;
                status.setText(!active ? Ui("后台未运行", "Not running", "停止中")
                               : worker.persistent && resume
                                   ? Ui("持续监听中", "Monitoring", "常時監視中")
                                   : Ui("本次启动期间监听", "Monitoring this launch", "今回のみ監視"));
                start.setEnabled(!active || !worker.persistent || !resume);
                stop.setEnabled(active || state == LoginState::On);
                reload();
            });
    };
    connect(&start, &QPushButton::clicked, &dialog,
            [&]
            {
                control(WorkerAction::Start);
            });
    connect(&stop, &QPushButton::clicked, &dialog,
            [&]
            {
                if (QMessageBox::question(
                        &dialog, Ui("停止后台", "Stop monitor", "監視を停止"),
                        Ui("结束本档案所有计时并关闭持续监听和登录恢复？游戏会继续运行。",
                           "Stop tracking this profile and disable monitoring at sign-in? Games will keep "
                           "running.",
                           "計測とログオン時の監視再開を停止しますか？ゲームは終了しません。"),
                        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
                {
                    control(WorkerAction::Stop);
                }
            });
    connect(&refresh, &QPushButton::clicked, &dialog,
            [&]
            {
                control(WorkerAction::Checkpoint);
            });
    connect(&select, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto files = QFileDialog::getOpenFileNames(
                    &dialog,
                    Ui("选择实际运行的程序，替代启动器计时",
                       "Select the actual game executables instead of the launcher",
                       "ランチャーに代わる計測プログラムを選択"),
                    QString(), Ui("程序 (*.exe)", "Programs (*.exe)", "プログラム (*.exe)"));
                std::vector<std::filesystem::path> paths;
                for (const auto& path : files)
                {
                    paths.emplace_back(FilePath(path));
                }
                if (!paths.empty())
                {
                    change(paths);
                }
            });
    connect(&reset, &QPushButton::clicked, &dialog,
            [&]
            {
                change(std::vector<std::filesystem::path>());
            });
    showPrograms(time.Programs());
    control(WorkerAction::Status);
#endif
    connect(&table, &QTableWidget::currentCellChanged, &dialog, selection);
    const auto modify = [&](bool erase)
    {
        const auto row = rows.at(table.currentRow());
        bool ok = false;
        Removal removal;
        std::int64_t seconds = 0;
        if (erase)
        {
            const auto impact = QString(Ui("从本机移除 %1 的会话？累计时长将减少 %2。快照和游戏文件保留。",
                                           "Remove the session from %1 on this device? Playtime drops by %2. "
                                           "Snapshots and game files stay intact.",
                                           "%1 の記録をこの端末から削除しますか？合計時間は %2 "
                                           "減ります。スナップショットとゲームファイルは保持されます。"))
                                    .arg(history::Time(row.started_at), history::Duration(row.seconds));
            removal = ConfirmRemoval(&dialog, Ui("移除会话", "Remove session", "記録を削除"), impact);
            ok = removal.confirmed;
        }
        else
        {
            seconds = QInputDialog::getInt(&dialog, Ui("修正游玩时长", "Edit playtime", "時間の訂正"),
                                           Ui("总秒数", "Total seconds", "合計秒数"),
                                           static_cast<int>(row.seconds), 0, INT_MAX, 1, &ok);
        }
        if (ok)
        {
            const auto result =
                erase ? time.Remove(row.id, row.revision, removal) : time.Edit(row.id, row.revision, seconds);
            if (const auto* error = std::get_if<Error>(&result))
            {
                Report(*error);
            }
            reload();
        }
    };
    connect(&edit, &QPushButton::clicked, &dialog,
            [&]
            {
                modify(false);
            });
    connect(&remove, &QPushButton::clicked, &dialog,
            [&]
            {
                modify(true);
            });
    connect(&close, &QPushButton::clicked, &dialog, &QDialog::accept);
    reload();
    dialog.exec();
    Refresh(game.id);
}
