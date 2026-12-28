#include "async.hpp"
#include "components/widgets.hpp"
#include "library_window.hpp"
#include "save_rules.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <memory>

using namespace atri;
using Json = Saves::Json;

namespace
{
constexpr int CandidateRole = Qt::UserRole;
constexpr int LocationRole = Qt::UserRole + 1;

// 等待进程不能占满负责启动游戏的线程池，尤其是只有一个可用线程时。
QThreadPool& MonitorPool()
{
    static QThreadPool pool;
    return pool;
}

void ShowCandidates(QTreeWidget& tree, const Json& matches)
{
    const QSignalBlocker block(tree);
    // 置信度排序可能让子目录排在父目录前。先标记所有候选，只在候选目录之下补齐中间层。
    QHash<QString, QTreeWidgetItem*> rows;
    QStringList paths;
    for (const auto& item : matches)
    {
        paths << QDir::fromNativeSeparators(QString::fromStdString(item.at("location").get<std::string>()));
        rows.insert(paths.back().toCaseFolded(), nullptr);
    }
    const auto folder = tree.style()->standardIcon(QStyle::SP_DirIcon);
    const auto file = tree.style()->standardIcon(QStyle::SP_FileIcon);
    for (int i = 0; i < paths.size(); ++i)
    {
        auto* row = tree.invisibleRootItem();
        const auto& location = paths.at(i);
        QString path;
        for (const auto& name : location.split('/'))
        {
            path += name;
            const auto key = path.toCaseFolded();
            if (row != tree.invisibleRootItem() || rows.contains(key))
            {
                auto*& child = rows[key];
                if (!child)
                {
                    const auto fullPath = QDir::toNativeSeparators(path);
                    child = new QTreeWidgetItem(row);
                    child->setText(0, name);
                    child->setCheckState(0, Qt::Unchecked);
                    child->setData(0, LocationRole, fullPath);
                    child->setToolTip(0, fullPath.toHtmlEscaped());
                    if (path != location)
                    {
                        child->setIcon(0, folder);
                        child->setText(
                            1, Ui("仅选择下列候选", "Select listed items only", "以下の候補のみ選択"));
                    }
                }
                row = child;
            }
            path += '/';
        }
        const auto& item = matches.at(i);
        const auto& root = item.at("root");
        if (!row->parent())
        {
            row->setText(
                0, QDir::toNativeSeparators(QString::fromStdString(root.at("path").get<std::string>())));
        }
        row->setData(0, CandidateRole, i);
        row->setIcon(0, root.at("kind") == "directory" ? folder : file);
        row->setText(1, SaveCandidateDetails(item));
        row->setToolTip(1, row->text(1).toHtmlEscaped());
    }
    tree.expandAll();
}

void CheckDescendants(QTreeWidgetItem& row, Qt::CheckState state)
{
    for (int i = 0; i < row.childCount(); ++i)
    {
        auto* child = row.child(i);
        child->setCheckState(0, state);
        CheckDescendants(*child, state);
    }
}

void UpdateChecks(QTreeWidgetItem& row)
{
    const QSignalBlocker block(row.treeWidget());
    CheckDescendants(row, row.checkState(0));
    for (auto* parent = row.parent(); parent; parent = parent->parent())
    {
        // 手动选齐可见文件也不代表同意备份未变动和未来新增的文件。只有分组节点可自动全选。
        bool all = !parent->data(0, CandidateRole).isValid();
        bool any = false;
        for (int i = 0; i < parent->childCount(); ++i)
        {
            const auto state = parent->child(i)->checkState(0);
            all &= state == Qt::Checked;
            any |= state != Qt::Unchecked;
        }
        parent->setCheckState(0, all ? Qt::Checked : any ? Qt::PartiallyChecked : Qt::Unchecked);
    }
}

void CollectChecked(const QTreeWidgetItem& parent, std::vector<int>& selected)
{
    for (int i = 0; i < parent.childCount(); ++i)
    {
        const auto* row = parent.child(i);
        const auto index = row->data(0, CandidateRole);
        if (row->checkState(0) == Qt::Checked && index.isValid())
        {
            // 整个目录只占一条规则，不能再添加与它重叠的文件。
            selected.push_back(index.toInt());
        }
        else if (row->checkState(0) != Qt::Unchecked)
        {
            CollectChecked(*row, selected);
        }
    }
}
} // namespace

struct LibraryWindow::SaveWatch : std::enable_shared_from_this<SaveWatch>
{
    std::int64_t revision = 0;
    std::stop_source stop;
    std::atomic_bool ready = false;
    std::optional<Result<Json>> result;
    bool prompted = false;

    void Start(LibraryWindow& window, const Saves::ProcessMonitor& monitor)
    {
        // 不让异步任务持有条目。关闭桌面、锁定隐私或关闭开关会释放条目并停止监控。
        const auto watch = weak_from_this();
        RunAsync(
            window,
            [monitor, token = stop.get_token(), watch]
            {
                return monitor(token,
                               [watch]
                               {
                                   if (auto current = watch.lock())
                                   {
                                       current->ready = true;
                                   }
                               });
            },
            [&window, watch](const Result<Json>& response)
            {
                if (auto current = watch.lock())
                {
                    if (const auto* report = std::get_if<Json>(&response))
                    {
                        current->revision = report->at("revision");
                    }
                    current->result = response;
                    window.UpdateLaunch();
                }
            },
            &MonitorPool());
    }

    ~SaveWatch()
    {
        stop.request_stop();
    }
};

void LibraryWindow::MonitorLaunch(const std::string& gameId, const LaunchRequest& request)
{
    RunAsync(
        *this,
        [saves = Saves(library_.File()), request]
        {
            return saves.RequestMonitor(request.installation_id, *request.expected_revision, true);
        },
        [this, gameId, request](const Result<Saves::ProcessMonitor>& response)
        {
            // 在启动之前开始等待，避免启动后的辅助动作延迟连接。拒绝授权仍按原权限启动。
            const auto* task = std::get_if<Saves::ProcessMonitor>(&response);
            if (settings_.value("autoSaveMonitor", true).toBool() && (!task || *task))
            {
                auto& entry = saveWatches_[request.installation_id];
                if (!entry || entry->result)
                {
                    entry = std::make_shared<SaveWatch>();
                    entry->revision = *request.expected_revision;
                    if (task)
                    {
                        entry->Start(*this, *task);
                    }
                    else
                    {
                        entry->result = std::get<Error>(response);
                    }
                    UpdateSaveMonitor(programs_->currentData().toString().toStdString());
                }
            }
            LaunchConfirmed(gameId, request);
        });
}

void LibraryWindow::UpdateSaveMonitor(const std::string& installation)
{
    const auto found = saveWatches_.find(installation);
    if (found == saveWatches_.end())
    {
        saveMonitor_->hide();
        return;
    }
    auto& watch = *found->second;
    // 启动后的界面刷新可能早于监控结束。由核心核对这次游玩状态变化和监控范围。
    if (Current() && Current()->revision > watch.revision &&
        (watch.result || Current()->revision != watch.revision + 1 || Current()->status != "playing"))
    {
        saveWatches_.erase(found);
        saveMonitor_->hide();
        return;
    }
    saveMonitor_->show();
    saveMonitor_->setEnabled(true);
    if (!watch.result)
    {
        if (watch.stop.stop_requested())
        {
            saveMonitor_->setText(Ui("正在停止存档监控…", "Stopping save monitor…", "監視を停止中…"));
            saveMonitor_->setEnabled(false);
        }
        else
        {
            saveMonitor_->setText(watch.ready
                                      ? Ui("存档监控中 · 停止并查看", "Monitoring saves · Stop and review",
                                           "セーブ監視中 · 停止して確認")
                                      : Ui("等待游戏进程 · 取消监控", "Waiting for game · Cancel monitor",
                                           "ゲーム待機中 · 監視を中止"));
        }
        return;
    }
    const auto* report = std::get_if<Json>(&*watch.result);
    if (!report)
    {
        saveMonitor_->setText(
            Ui("未能监控存档 · 查看原因", "Save monitor unavailable · Details", "セーブ監視不可 · 詳細"));
        return;
    }
    const auto count = report->at("directories").size() + report->at("candidates").size();
    if (!count)
    {
        saveMonitor_->setText(Ui("未发现存档 · 查看说明", "No save candidates · Details", "候補なし · 詳細"));
        return;
    }
    saveMonitor_->setText(
        QString(Ui("查看 %1 个存档候选", "Review %1 save candidates", "セーブ候補 %1 件を確認")).arg(count));
    // 超时收尾时游戏可能还在前台。只在退出或用户主动停止后提示一次，避免打断游玩。
    if (!watch.prompted && (state_ == RunState::Idle || watch.stop.stop_requested()) &&
        saveMonitor_->isVisible() && !isMinimized() && !QApplication::activeModalWidget())
    {
        watch.prompted = true;
        QTimer::singleShot(0, saveMonitor_,
                           [this, installation]
                           {
                               if (programs_->currentData().toString().toStdString() == installation &&
                                   saveMonitor_->isVisible() && !QApplication::activeModalWidget())
                               {
                                   ReviewSaveMonitor();
                               }
                           });
    }
}

void LibraryWindow::ReviewSaveMonitor()
{
    const auto id = programs_->currentData().toString().toStdString();
    const auto found = saveWatches_.find(id);
    if (found == saveWatches_.end())
    {
        return;
    }
    const auto watch = found->second;
    if (!watch->result)
    {
        watch->stop.request_stop();
        if (!watch->ready)
        {
            saveWatches_.erase(found);
        }
        UpdateSaveMonitor(id);
        return;
    }
    watch->prompted = true;
    const auto* report = std::get_if<Json>(&*watch->result);
    if (!report || report->at("candidates").empty())
    {
        const auto reason = report ? QString(Ui("本次未发现存档文件。", "No saves were detected.",
                                                "セーブファイルが見つかりませんでした。"))
                                   : ErrorText(std::get<Error>(*watch->result));
        QMessageBox::information(
            this, Ui("存档监控", "Save monitor", "セーブ監視"),
            reason + "\n" +
                Ui("可在“存档与快照 → 存档规则 → 监控游戏进程”中重试或选择目录监听。",
                   "Retry or watch folders under Saves → Save rules → Monitor game.",
                   "「セーブ → 保存ルール → ゲームプロセスを監視」で再試行またはフォルダー監視ができます。"));
        saveWatches_.erase(id);
        UpdateLaunch();
        return;
    }
    const auto executable = programs_->currentData(Qt::ToolTipRole).toString();
    const Saves saves(library_.File());
    const auto selected = MonitorSaveFiles(*this, saves, id, watch->revision, {}, nullptr, *report).roots;
    if (selected.empty())
    {
        return;
    }
    const auto info = saves.Rules(id, true);
    if (const auto* error = std::get_if<Error>(&info))
    {
        Report(*error);
        return;
    }
    const auto& rules = std::get<Json>(info);
    if (rules.at("revision") != watch->revision || !rules.at("rules").is_null())
    {
        saveWatches_.erase(id);
        Refresh();
        return;
    }
    if (EditSaveRules(*this, saves, rules, executable, {}, selected))
    {
        saveWatches_.erase(id);
        Refresh(rules.at("game_id").get<std::string>(), true);
    }
}

SaveMonitorSelection MonitorSaveFiles(QWidget& parent, const Saves& saves, const std::string& installation,
                                      std::int64_t& revision, const std::function<void()>& launch,
                                      const Json* replacementTarget, const Json& previous)
{
    const auto title = Ui("监控游戏进程", "Monitor game", "ゲームプロセスを監視");
    const auto result = saves.MonitorPlan(installation, revision);
    if (const auto* error = std::get_if<Error>(&result))
    {
        QMessageBox::warning(&parent, title, ErrorText(*error));
        return {};
    }
    const auto& plan = std::get<Json>(result);
    QDialog dialog(&parent);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(title);
    dialog.resize(750, 260);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    QStringList programs;
    for (const auto& program : plan.at("programs"))
    {
        programs << QString::fromStdString(program.get<std::string>());
    }
    QLabel target(programs.join("\n"));
    target.setWordWrap(true);
    target.setTextFormat(Qt::PlainText);
    target.setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(&target);
    QComboBox mode;
    mode.setObjectName("monitorMode");
    mode.addItem(Ui("按进程跟踪写入和改名", "Trace writes and renames by process",
                    "プロセスの書き込みと名前変更を追跡"));
    mode.addItem(
        Ui("游戏运行期间监听目录", "Watch folders during play", "ゲーム実行中のフォルダー変更を監視"));
    layout->addWidget(&mode);
    QLabel explanation, status;
    for (auto* label : {&explanation, &status})
    {
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        layout->addWidget(label);
    }
    QListWidget scopes;
    scopes.setObjectName("monitorFolders");
    scopes.setAlternatingRowColors(true);
    scopes.setTextElideMode(Qt::ElideMiddle);
    layout->addWidget(&scopes, 1);
    QTreeWidget tree;
    tree.setObjectName("monitorLocations");
    tree.setHeaderLabels(QStringList()
                         << Ui("目录和文件", "Folders and files", "フォルダーとファイル")
                         << Ui("用途、置信度和依据", "Type, confidence and evidence", "用途・信頼度・根拠"));
    tree.setColumnWidth(0, 290);
    tree.setStyleSheet("QTreeWidget::item { padding: 4px 0; }");
    tree.setUniformRowHeights(true);
    tree.setAlternatingRowColors(true);
    tree.setTextElideMode(Qt::ElideMiddle);
    tree.hide();
    layout->addWidget(&tree, 1);
    QLineEdit path;
    path.setReadOnly(true);
    path.hide();
    layout->addWidget(&path);
    auto* replacement = new QHBoxLayout;
    QCheckBox replace(Ui("替换原位置", "Replace location", "元の場所を置き換える"));
    replace.setObjectName("replaceSaveLocation");
    QLineEdit original(replacementTarget ? SaveRootLabel(*replacementTarget) : QString());
    original.setReadOnly(true);
    original.setCursorPosition(0);
    original.setToolTip(original.text().toHtmlEscaped());
    replace.hide();
    original.hide();
    replacement->addWidget(&replace);
    replacement->addWidget(&original, 1);
    layout->addLayout(replacement);
    auto* buttons = new QHBoxLayout;
    QPushButton play(Ui("启动游戏", "Play", "ゲームを起動")), cancel(Ui("取消", "Cancel", "キャンセル")),
        action;
    play.setHidden(!launch);
    play.setAutoDefault(false);
    action.setObjectName("primary");
    SetRole(action, desktop::ButtonRole::Primary);
    buttons->addWidget(&play);
    QLabel selectionCount;
    selectionCount.hide();
    buttons->addWidget(&selectionCount);
    buttons->addStretch();
    buttons->addWidget(&cancel);
    buttons->addWidget(&action);
    layout->addLayout(buttons);
    action.setDefault(true);

    Json matches = Json::array();
    std::stop_source stop;
    QTimer poll;
    auto ready = std::make_shared<std::atomic_bool>(false);
    bool running = false;
    const auto setup = [&]
    {
        const bool folders = mode.currentIndex() == 1;
        explanation.setText(
            folders
                ? Ui("勾选要监听的目录。只列出游戏运行期间的疑似存档，其他程序也可能写入这些文件。",
                     "Choose folders to watch during play. Other programs may also write these files.",
                     "監視するフォルダーを選択してください。ほかのプログラムの変更も含まれる場合があります。")
                : Ui("开始时会为 atribox-monitor.exe "
                     "申请管理员权限。只跟踪上方程序写入或改名的本机文件，不读取文件内容。",
                     "Windows will ask for administrator access for atribox-monitor.exe. Only local writes "
                     "and renames by the listed programs are tracked. File contents are not read.",
                     "監視開始時に atribox-monitor.exe の管理者権限を要求します。上記のプログラムによる"
                     "書き込みと名前変更を追跡し、ファイルの内容は読みません。"));
        status.setText(Ui("可连接已运行的游戏。请在显示“监控中”后存档。等待和监控各限 10 分钟。",
                          "You can attach to a running game. Save once Monitoring appears. Waiting and "
                          "monitoring each last up to 10 minutes.",
                          "実行中のゲームも対象です。「監視中」と表示されてからセーブしてください。待機と監視"
                          "は各10分までです。"));
        scopes.setVisible(folders);
        scopes.setEnabled(true);
        // 重试时保留用户缩小的监听范围，不能重新选中已排除的目录。
        if (folders && !scopes.count())
        {
            for (const auto& folder : plan.at("folders"))
            {
                auto* row = new QListWidgetItem(QString::fromStdString(folder.get<std::string>()), &scopes);
                row->setCheckState(Qt::Checked);
            }
        }
        dialog.resize(dialog.width(), folders ? 450 : 260);
        action.setText(folders
                           ? Ui("开始监控", "Start monitoring", "監視開始")
                           : Ui("申请管理员权限并监控", "Start as administrator", "管理者権限で監視開始"));
        action.setEnabled(true);
        play.setEnabled(true);
        mode.setEnabled(true);
    };
    setup();
    QObject::connect(&mode, &QComboBox::currentIndexChanged, &dialog, setup);
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    if (launch)
    {
        QObject::connect(&play, &QPushButton::clicked, &dialog, launch);
    }
    QObject::connect(&poll, &QTimer::timeout, &dialog,
                     [&]
                     {
                         if (ready->load())
                         {
                             poll.stop();
                             play.setEnabled(false);
                             status.setText(Ui(
                                 "监控中。请在游戏内存档，然后退出游戏，或点击“停止并查看”。",
                                 "Monitoring. Save in the game, then exit or choose Stop and review.",
                                 "監視中。セーブしてゲームを終了するか、「停止して確認」を押してください。"));
                             action.setText(Ui("停止并查看", "Stop and review", "停止して確認"));
                         }
                     });
    QObject::connect(&tree, &QTreeWidget::currentItemChanged, &dialog,
                     [&](const QTreeWidgetItem* row)
                     {
                         if (row)
                         {
                             path.setText(row->data(0, LocationRole).toString());
                             path.setCursorPosition(0);
                         }
                     });
    std::vector<int> selected;
    const auto updateSelectionAction = [&]
    {
        selected.clear();
        CollectChecked(*tree.invisibleRootItem(), selected);
        selectionCount.setText(
            QString(Ui("已选位置 %1 / 64", "Selected locations %1 / 64", "選択した場所 %1 / 64"))
                .arg(selected.size()));
        // 新目录包含原文件时不能直接追加。留在结果页，让玩家确认替换，无需再运行一次游戏。
        const bool overlap =
            replacementTarget && !replace.isChecked() &&
            std::ranges::any_of(selected,
                                [&](int i)
                                {
                                    return SaveRootsOverlap(*replacementTarget, matches.at(i).at("root"));
                                });
        action.setEnabled(!overlap && !selected.empty() && selected.size() <= 64);
        action.setText(overlap
                           ? Ui("请勾选“替换原位置”", "Check Replace location", "置き換えを選択してください")
                       : replace.isChecked() ? Ui("应用到列表", "Apply to list", "リストに反映")
                                             : Ui("添加所选候选", "Add selected", "選択した候補を追加"));
    };
    QObject::connect(&replace, &QCheckBox::toggled, &dialog, updateSelectionAction);
    QObject::connect(&tree, &QTreeWidget::itemChanged, &dialog,
                     [&](QTreeWidgetItem* current)
                     {
                         UpdateChecks(*current);
                         updateSelectionAction();
                     });
    const auto finished = [&](const Result<Json>& response)
    {
        poll.stop();
        running = false;
        if (const auto* error = std::get_if<Error>(&response))
        {
            if (error->code == "FILE_TRACE_DENIED" || error->code == "FILE_TRACE_UNAVAILABLE")
            {
                // 切换只展示目录清单。监听范围须经用户重新确认。
                mode.setCurrentIndex(1);
            }
            else
            {
                setup();
            }
            status.setText(ErrorText(*error));
            return;
        }
        const auto& report = std::get<Json>(response);
        revision = report.at("revision");
        const auto& files = report.at("candidates");
        matches = report.at("directories");
        const auto folders = matches.size();
        matches.insert(matches.end(), files.begin(), files.end());
        if (matches.empty())
        {
            setup();
            status.setText(
                Ui("未发现新的候选文件。可重新监控并手动存档，或尝试其他模式。",
                   "No new candidates. Try saving again while monitoring or change the mode.",
                   "新しい候補がありません。監視中にもう一度セーブするか、モードを変更してください。"));
        }
        else
        {
            scopes.hide();
            ShowCandidates(tree, matches);
            tree.show();
            tree.setCurrentItem(tree.topLevelItem(0));
            selectionCount.show();
            path.show();
            play.hide();
            dialog.resize(std::max(dialog.width(), 880), 540);
            mode.hide();
            explanation.setVisible(folders > 0);
            explanation.setText(Ui(
                "勾选候选目录会全选下方文件，并备份子目录、未变动和以后新增的文件。目录半选时只备份勾选项。",
                "Checking a suggested folder selects all items below it and includes subfolders, unchanged "
                "and future files. A partial check includes only checked items.",
                "候補フォルダーを選ぶと配下をすべて選択し、未変更のファイルや今後の追加分も含めます。"
                "一部選択のときはチェックした項目だけを保存します。"));
            status.setText(QString(Ui("候选目录 %1 个，文件 %2 个。", "%1 suggested folders and %2 files.",
                                      "候補フォルダー %1 件、ファイル %2 件。"))
                               .arg(folders)
                               .arg(files.size()));
            if (replacementTarget)
            {
                replace.show();
                original.show();
            }
            updateSelectionAction();
        }
        if (report.at("incomplete").get<bool>())
        {
            status.setText(status.text() +
                           Ui(" 监控达到上限或有事件丢失，结果可能不完整。",
                              " Limit reached or events lost. Results may be incomplete.",
                              " 上限到達またはイベント欠落のため、結果が不完全な可能性があります。"));
        }
    };
    QObject::connect(
        &action, &QPushButton::clicked, &dialog,
        [&]
        {
            if (!matches.empty())
            {
                dialog.accept();
                return;
            }
            if (running)
            {
                poll.stop();
                action.setEnabled(false);
                stop.request_stop();
                return;
            }
            std::vector<std::filesystem::path> folders;
            if (mode.currentIndex() == 1)
            {
                for (int i = 0; i < scopes.count(); ++i)
                {
                    if (scopes.item(i)->checkState() == Qt::Checked)
                    {
                        folders.push_back(FilePath(scopes.item(i)->text()));
                    }
                }
                if (folders.empty())
                {
                    status.setText(Ui("请至少勾选一个目录。", "Select at least one folder.",
                                      "フォルダーを選択してください。"));
                    return;
                }
            }
            running = true;
            mode.setEnabled(false);
            scopes.setEnabled(false);
            action.setText(Ui("停止等待", "Stop waiting", "待機を停止"));
            status.setText(
                Ui("等待上方程序运行。请启动游戏，检测到进程后再存档。",
                   "Waiting for a listed program. Start the game and wait for detection before saving.",
                   "上記のプログラムを待機しています。ゲームを起動して検出後にセーブしてください。"));
            ready->store(false);
            poll.start(100);
            stop = std::stop_source();
            RunAsync(
                action,
                [saves, installation, revision, folders, token = stop.get_token(), ready]
                {
                    const auto attached = [ready]
                    {
                        ready->store(true);
                    };
                    if (!folders.empty())
                    {
                        return saves.Monitor(installation, revision, folders, token, attached);
                    }
                    const auto request = saves.RequestMonitor(installation, revision, false);
                    if (const auto* error = std::get_if<Error>(&request))
                    {
                        return Result<Json>(*error);
                    }
                    return std::get<Saves::ProcessMonitor>(request)(token, attached);
                },
                finished, &MonitorPool());
        });
    if (!previous.is_null())
    {
        // 自动监控已经结束。沿用同一套多选和路径核对，不再次启动跟踪。
        mode.hide();
        explanation.hide();
        finished(previous);
    }
    SaveMonitorSelection selection;
    if (dialog.exec() == QDialog::Accepted)
    {
        selection.replace = replace.isChecked();
        for (int index : selected)
        {
            selection.roots.push_back(matches.at(index).at("root"));
        }
    }
    stop.request_stop();
    return selection;
}
