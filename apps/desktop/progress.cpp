#include "sync.hpp"

#include "application/sync.hpp"
#include "async.hpp"
#include "history.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
using namespace atri;
using Json = Sync::Json;

QString Text(const Json& row, const char* key)
{
    return QString::fromStdString(row.at(key).get<std::string>());
}

QString RouteLabel(const Json& choice)
{
    return QString(Ui("设备 %1  ·  %2  ·  时长 %3  ·  %4", "Device %1  ·  %2  ·  Played %3  ·  %4",
                      "端末 %1  ·  %2  ·  プレイ時間 %3  ·  %4"))
        .arg(Text(choice, "device_id").left(8), history::Time(choice.at("created_at")),
             history::Duration(choice.at("seconds")),
             QLocale().formattedDataSize(choice.at("size").get<qint64>()));
}

QString Details(const Json& plan, const Json& choice)
{
    QStringList lines;
    lines << Ui("本机当前快照    ", "Local snapshot    ", "現在の保存    ") + Text(plan, "head_id")
          << Ui("目标快照    ", "Remote snapshot    ", "リモートの保存    ") + Text(choice, "id");
    if (choice.at("base_id") != "")
    {
        lines << Ui("共同祖先    ", "Common ancestor    ", "共通の保存    ") + Text(choice, "base_id");
    }
    if (plan.at("local_changed"))
    {
        lines << Ui("本机还有未备份的变化。", "Local saves have unbacked changes.",
                    "未保存のローカル変更があります。");
    }
    lines << "";
    if (choice.at("state") == "incompatible")
    {
        lines << Ui("存档根与本机规则不一致，无法恢复。",
                    "Save roots differ from the local rules. Restore is unavailable.",
                    "保存先の設定が異なるため復元できません。");
    }
    else
    {
        if (choice.at("state") == "local_ahead")
        {
            lines << Ui("本机进度更新，请使用本机存档。", "Local saves are ahead. Play locally.",
                        "ローカルの進行が新しいため、そのまま起動してください。");
        }
        lines << history::Changes(choice.at("changes"));
    }
    return lines.join("\n");
}
} // namespace

bool ChooseProgress(QWidget& parent, const std::filesystem::path& file, const std::string& installation)
{
    const Sync service(file);
    const auto listed = service.ProgressTargets(installation);
    if (const auto* error = std::get_if<Error>(&listed))
    {
        QMessageBox::warning(&parent, QString::fromStdString(error->code),
                             QString::fromStdString(error->message));
        return false;
    }
    const auto& targets = std::get<Json>(listed);
    if (targets.empty())
    {
        return true;
    }
    TaskDialog dialog(&parent);
    dialog.setWindowTitle(Ui("启动前选择进度", "Choose progress before launch", "起動前に進行状況を選択"));
    dialog.resize(650, 380);
    auto* layout = new QVBoxLayout(&dialog);
    auto* header = new QHBoxLayout;
    QComboBox source, routes;
    for (const auto& target : targets)
    {
        auto name = Text(target, "name");
        if (target.at("trigger") == "manual")
        {
            name += Ui(" · 手动", " · Manual", " · 手動");
        }
        source.addItem(name);
    }
    QPushButton check(Ui("检查进度", "Check progress", "進行状況を確認"));
    header->addWidget(&source, 1);
    header->addWidget(&check);
    layout->addLayout(header);
    QLabel status;
    status.setWordWrap(true);
    status.setTextFormat(Qt::PlainText);
    layout->addWidget(&status);
    layout->addWidget(&routes);
    QPlainTextEdit details;
    details.setReadOnly(true);
    layout->addWidget(&details, 1);
    auto* bar = new QHBoxLayout;
    QPushButton cancel(Ui("取消启动", "Cancel launch", "起動を中止")),
        local(Ui("使用本机进度启动", "Play locally", "ローカルで起動")),
        restore(Ui("备份并恢复后启动", "Back up, restore and play", "バックアップ・復元して起動"));
    cancel.setDefault(true);
    restore.setAutoDefault(false);
    restore.setObjectName("primary");
    bar->addWidget(&cancel);
    bar->addStretch();
    bar->addWidget(&local);
    bar->addWidget(&restore);
    layout->addLayout(bar);
    Json plan;
    SyncRequest request;
    request.progress = true;
    request.installation = installation;
    const auto reset = [&]
    {
        routes.clear();
        routes.hide();
        restore.setEnabled(false);
        plan = nullptr;
        details.clear();
        status.setText(Ui("请选择要检查的目标。离线时可以直接使用本机进度。",
                          "Select a target to check, or play locally while offline.",
                          "確認する同期先を選択してください。オフラインでも起動できます。"));
    };
    QObject::connect(&source, &QComboBox::currentIndexChanged, &dialog, reset);
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(&local, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(&routes, &QComboBox::currentIndexChanged, &dialog,
                     [&](int index)
                     {
                         if (index >= 0)
                         {
                             const auto& row = plan.at("choices").at(index);
                             details.setPlainText(Details(plan, row));
                             restore.setEnabled(row.at("selectable").get<bool>());
                         }
                     });
    QObject::connect(
        &check, &QPushButton::clicked, &dialog,
        [&]
        {
            reset();
            const auto& target = targets.at(source.currentIndex());
            request.remote = target.at("name").get<std::string>();
            request.expectedPolicy = target.at("policy_state").get<std::string>();
            request.preview = true;
            source.setEnabled(false);
            check.setEnabled(false);
            status.setText(Ui("正在核对进度，可直接使用本机存档。",
                              "Checking progress. You can still play locally.",
                              "確認中です。ローカルの保存で起動できます。"));
            RunAsync(
                dialog,
                [service, request]
                {
                    return service.Run(request);
                },
                [&](Result<Json> response)
                {
                    source.setEnabled(true);
                    check.setEnabled(true);
                    if (const auto* error = std::get_if<Error>(&response))
                    {
                        status.setText(QString::fromStdString(error->message));
                        details.setPlainText(QString::fromStdString(error->code));
                        return;
                    }
                    plan = std::get<Json>(std::move(response));
                    const auto& state = plan.at("state");
                    if (state == "no_remote" || state == "current" || state == "local_ahead")
                    {
                        dialog.accept();
                        return;
                    }
                    status.setText(
                        state == "remote_ahead"
                            ? Ui("发现新的远端进度。恢复前会保护本机存档。",
                                 "New remote progress found. Local saves will be backed up first.",
                                 "新しい進行状況があります。復元前にローカルの保存を保護します。")
                            : Ui("请核对来源和文件差异，再选择进度。继续使用本机进度不会覆盖任何存档。",
                                 "Review the source and file changes. Playing locally keeps your saves "
                                 "unchanged.",
                                 "端末と変更を確認してください。ローカルで起動すると保存は変更されません。"));
                    for (const auto& row : plan.at("choices"))
                    {
                        routes.addItem(RouteLabel(row), Text(row, "id"));
                    }
                    routes.show();
                });
        });
    QObject::connect(&restore, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         auto apply = request;
                         apply.preview = false;
                         apply.confirmed = true;
                         apply.expectedState = plan.at("sync_state").get<std::string>();
                         apply.tag = routes.currentData().toString().toStdString();
                         // 已经确认覆盖时不能让启动或取消绕过正在进行的回滚保护。
                         dialog.setEnabled(false);
                         status.setText(Ui("正在取回、备份并核对恢复结果…",
                                           "Downloading, backing up and verifying…",
                                           "取得、バックアップ、復元内容の確認中…"));
                         RunAsync(
                             dialog,
                             [service, apply]
                             {
                                 return service.Run(apply);
                             },
                             [&](const Result<Json>& response)
                             {
                                 dialog.setEnabled(true);
                                 if (const auto* error = std::get_if<Error>(&response))
                                 {
                                     reset();
                                     status.setText(QString::fromStdString(error->message));
                                     details.setPlainText(QString::fromStdString(error->code));
                                     return;
                                 }
                                 dialog.accept();
                             });
                     });
    reset();
    if (targets.size() == 1 && targets.front().at("trigger") != "manual")
    {
        QTimer::singleShot(0, &check, &QPushButton::click);
    }
    return dialog.exec() == QDialog::Accepted;
}
