#include "async.hpp"
#include "save_rules.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <atomic>
#include <memory>

using namespace atri;
using Json = Saves::Json;

Json MonitorSaveFiles(QWidget& parent, const Saves& saves, const std::string& installation,
                      std::int64_t revision, const std::function<void()>& launch)
{
    const auto title = Ui("监控游戏进程", "Monitor game", "ゲームプロセスを監視");
    const auto result = saves.MonitorPlan(installation, revision);
    if (const auto* error = std::get_if<Error>(&result))
    {
        QMessageBox::warning(&parent, title, ErrorText(*error));
        return Json::array();
    }
    const auto& plan = std::get<Json>(result);
    QDialog dialog(&parent);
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
    QListWidget list;
    list.setObjectName("monitorLocations");
    list.setAlternatingRowColors(true);
    list.setTextElideMode(Qt::ElideMiddle);
    layout->addWidget(&list, 1);
    QLineEdit path;
    path.setReadOnly(true);
    path.hide();
    layout->addWidget(&path);
    auto* buttons = new QHBoxLayout;
    QPushButton play(Ui("启动游戏", "Play", "ゲームを起動")), cancel(Ui("取消", "Cancel", "キャンセル")),
        action;
    play.setHidden(!launch);
    play.setAutoDefault(false);
    action.setObjectName("primary");
    buttons->addWidget(&play);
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
                : Ui("通过 Windows "
                     "实时跟踪查找上方程序写入或改名的本机文件。需要系统跟踪权限，不读取文件内容。",
                     "Find local files written or renamed by the programs above. Requires Windows tracing "
                     "permission. File contents are not read.",
                     "上記のプログラムによる書き込みと名前変更を検出します。Windows "
                     "の追跡権限が必要です。ファイルの内容は読みません。"));
        status.setText(Ui("可连接已运行的游戏。请在显示“监控中”后存档。等待和监控各限 10 分钟。",
                          "You can attach to a running game. Save once Monitoring appears. Waiting and "
                          "monitoring each last up to 10 minutes.",
                          "実行中のゲームも対象です。「監視中」と表示されてからセーブしてください。待機と監視"
                          "は各10分までです。"));
        list.setVisible(folders);
        list.setEnabled(true);
        // 重试时保留用户缩小的监听范围，不能重新选中已排除的目录。
        if (folders && !list.count())
        {
            for (const auto& folder : plan.at("folders"))
            {
                auto* row = new QListWidgetItem(QString::fromStdString(folder.get<std::string>()), &list);
                row->setCheckState(Qt::Checked);
            }
        }
        dialog.resize(dialog.width(), folders ? 450 : 260);
        action.setText(Ui("开始监控", "Start monitoring", "監視開始"));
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
    QObject::connect(&list, &QListWidget::currentRowChanged, &dialog,
                     [&](int index)
                     {
                         if (index >= 0 && !matches.empty())
                         {
                             path.setText(
                                 QString::fromStdString(matches.at(index).at("location").get<std::string>()));
                             path.setCursorPosition(0);
                         }
                     });
    const auto checked = [&]
    {
        std::vector<int> indices;
        for (int i = 0; i < list.count(); ++i)
        {
            if (list.item(i)->checkState() == Qt::Checked)
            {
                indices.push_back(i);
            }
        }
        return indices;
    };
    QObject::connect(&list, &QListWidget::itemChanged, &dialog,
                     [&]
                     {
                         if (!matches.empty())
                         {
                             const auto count = checked().size();
                             action.setEnabled(count > 0 && count <= 64);
                         }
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
        matches = report.at("candidates");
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
            list.clear();
            list.setEnabled(true);
            list.show();
            path.show();
            play.hide();
            dialog.resize(dialog.width(), 450);
            {
                const QSignalBlocker block(list);
                for (const auto& item : matches)
                {
                    auto* row = new QListWidgetItem(SaveCandidateLabel(item), &list);
                    row->setCheckState(Qt::Unchecked);
                }
            }
            list.setCurrentRow(0);
            status.setText(QString(Ui("发现 %1 个候选文件。请勾选要保护的存档，最多 64 项。",
                                      "%1 candidates. Check the saves to protect (up to 64).",
                                      "候補は %1 件です。保護するファイルを64件まで選択してください。"))
                               .arg(matches.size()));
            action.setText(Ui("添加所选候选", "Add selected", "選択した候補を追加"));
            action.setEnabled(false);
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
                for (int i : checked())
                {
                    folders.push_back(FilePath(list.item(i)->text()));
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
            list.setEnabled(false);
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
                    return saves.Monitor(installation, revision, folders, token,
                                         [ready]
                                         {
                                             ready->store(true);
                                         });
                },
                finished);
        });
    Json selected = Json::array();
    if (dialog.exec() == QDialog::Accepted)
    {
        for (int index : checked())
        {
            selected.push_back(matches.at(index).at("root"));
        }
    }
    stop.request_stop();
    return selected;
}
