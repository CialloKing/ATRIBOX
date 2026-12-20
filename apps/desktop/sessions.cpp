#include "library_window.hpp"

#include "application/sessions.hpp"
#include "application/worker.hpp"
#include "async.hpp"

#include <QComboBox>
#include <QDateTime>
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

using namespace atri;
namespace
{
QString Duration(std::int64_t seconds)
{
    return QString("%1:%2:%3")
        .arg(seconds / 3600)
        .arg(seconds / 60 % 60, 2, 10, QChar('0'))
        .arg(seconds % 60, 2, 10, QChar('0'));
}

QString Time(const std::string& value)
{
    return QDateTime::fromString(QString::fromStdString(value), Qt::ISODateWithMs)
        .toLocalTime()
        .toString("yyyy-MM-dd hh:mm:ss");
}

QString State(const Session& session)
{
    return session.state == "interrupted" ? "中断" : session.state == "running" ? "计时中" : "已结束";
}
} // namespace

void LibraryWindow::ShowSessions()
{
    if (!Current())
    {
        return;
    }
    const auto game = *Current();
    auto revision = game.revision;
    const auto installation = programs_->currentData().toString().toStdString();
    Playtime time(library_.File());
    Sessions rows;

    QDialog dialog(this);
    dialog.setWindowTitle("游玩记录 · " + QString::fromStdString(game.title));
    dialog.resize(836, 520);
    dialog.setStyleSheet(
        "QDialog {background:#f5f8fc;} QTableWidget {background:white; border:1px solid #dce5f0;}"
        "QHeaderView::section {background:#edf3fb; padding:8px; border:none; color:#526e90;}"
        "QTableWidget::item:selected {background:#dcecff; color:#165aab;}");
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    auto* controls = new QHBoxLayout;
    QLabel status;
    QPushButton start("持续监听"), stop("停止后台"), refresh("刷新计时");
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
    QPushButton select("选择实际游戏程序…"), reset("恢复默认");
    tracking->addWidget(&select);
    tracking->addWidget(&reset);
    tracking->addStretch();
    layout->addLayout(tracking);
    reset.setEnabled(!installation.empty());
    select.setEnabled(!installation.empty());
    QLabel summary;
    summary.setObjectName("title");
    layout->addWidget(&summary);
    QTableWidget table(0, 5);
    table.setHorizontalHeaderLabels(QStringList()
                                    << "版本" << "开始" << "最近计时点" << "游玩时长" << "状态");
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
    QPushButton edit("修正时长"), remove("移除会话"), close("关闭");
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
            const auto values = QStringList() << QString::fromStdString(name) << Time(row.started_at)
                                              << Time(row.checked_at) << Duration(row.seconds) << State(row);
            for (int col = 0; col < table.columnCount(); ++col)
            {
                table.setItem(index, col, new QTableWidgetItem(values[col]));
            }
        }
        summary.setText(QString("%1 次游玩   ·   %2").arg(rows.size()).arg(Duration(total)));
        selection();
    };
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
        programs.setText(names.empty() ? "请先选择一个安装实例" : "计时程序\n" + names.join("\n"));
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
        status.setText("正在检查后台…");
        RunAsync(
            dialog,
            [file = library_.File(), action]
            {
                return ControlWorker(file, action);
            },
            [&, action](const Result<WorkerStatus>& result)
            {
                refresh.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status.setText(QString::fromStdString(error->message));
                    start.setEnabled(true);
                    return;
                }
                const auto& worker = std::get<WorkerStatus>(result);
                const auto active = worker.pid != 0 && action != WorkerAction::Stop;
                status.setText(!active             ? "后台未运行"
                               : worker.persistent ? "持续监听中"
                                                   : "本次启动期间监听");
                start.setEnabled(!active || !worker.persistent);
                stop.setEnabled(active);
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
                        &dialog, "停止后台", "结束本档案所有计时并停止监听？游戏会继续运行。",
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
                    &dialog, "选择实际运行的程序，替代启动器计时", QString(), "程序 (*.exe)");
                std::vector<std::filesystem::path> paths;
                for (const auto& path : files)
                {
                    paths.emplace_back(path.toStdWString());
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
    connect(&table, &QTableWidget::currentCellChanged, &dialog, selection);
    const auto modify = [&](bool erase)
    {
        const auto row = rows.at(table.currentRow());
        bool ok = false;
        std::int64_t seconds = 0;
        if (erase)
        {
            ok = QMessageBox::question(&dialog, "移除会话", "移除选中的游玩记录？",
                                       QMessageBox::Yes | QMessageBox::Cancel,
                                       QMessageBox::Cancel) == QMessageBox::Yes;
        }
        else
        {
            seconds = QInputDialog::getInt(&dialog, "修正游玩时长", "总秒数", static_cast<int>(row.seconds),
                                           0, INT_MAX, 1, &ok);
        }
        if (ok)
        {
            const auto result = time.Edit(row.id, row.revision, seconds, erase);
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
    showPrograms(time.Programs());
    reload();
    control(WorkerAction::Status);
    dialog.exec();
    Refresh(game.id);
}
