#include "sync.hpp"

#include "application/sync.hpp"
#include "async.hpp"
#include "history.hpp"
#include "task_dialog.hpp"

#include <QComboBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

using namespace atri;

namespace
{
using Json = Sync::Json;

QString Text(const Json& row, const char* key)
{
    return QString::fromStdString(row.at(key).get<std::string>());
}

bool Read(QWidget& parent, Result<Json> result, Json& data)
{
    if (const auto* error = std::get_if<Error>(&result))
    {
        QMessageBox::warning(&parent, "Git 同步", QString::fromStdString(error->message));
        return false;
    }
    data = std::get<Json>(std::move(result));
    return true;
}

QString Add(QWidget& parent, const Sync& service)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle("添加私人 Git 数据仓库");
    dialog.resize(600, 240);
    auto* layout = new QFormLayout(&dialog);
    QLineEdit name, url;
    url.setPlaceholderText("HTTPS、SSH 地址或本地裸仓库绝对路径");
    QSpinBox keep;
    keep.setRange(1, 10000);
    keep.setValue(3);
    auto* path = new QHBoxLayout;
    QPushButton choose("选择目录");
    path->addWidget(&url);
    path->addWidget(&choose);
    layout->addRow("目标名称", &name);
    layout->addRow("仓库", path);
    layout->addRow("每个版本保留的普通快照", &keep);
    layout->addRow(new QLabel("请使用独立的私人仓库。凭据交由系统 Git 管理。"));
    QPushButton submit("确认添加");
    submit.setObjectName("primary");
    layout->addRow(&submit);
    QObject::connect(&choose, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto selected =
                             QFileDialog::getExistingDirectory(&dialog, "选择已初始化的裸仓库");
                         if (!selected.isEmpty())
                         {
                             url.setText(selected);
                         }
                     });
    Json added;
    QObject::connect(&submit, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         if (Read(dialog,
                                  service.Add(name.text().trimmed().toStdString(),
                                              url.text().trimmed().toStdString(), keep.value(), true),
                                  added))
                         {
                             dialog.accept();
                         }
                     });
    return dialog.exec() == QDialog::Accepted ? Text(added, "name") : QString();
}

QString Description(const Json& stats, const QString& edition)
{
    QStringList lines;
    auto bytes = [&](const char* key)
    {
        return QLocale().formattedDataSize(stats.at(key).get<qint64>());
    };
    lines << QString("存档合计 %1    去重后 %2    可达对象 %3    本地缓存 %4")
                 .arg(bytes("logical_bytes"), bytes("unique_bytes"), bytes("reachable_bytes"),
                      bytes("cache_bytes"));
    lines << QString("仓库内共 %1 条会话，%2 份快照，已淘汰 %3 份。")
                 .arg(stats.at("sessions").get<int>())
                 .arg(stats.at("snapshots").size())
                 .arg(stats.at("expired").size());
    for (const auto& anomaly : stats.at("anomalies"))
    {
        lines << Text(anomaly, "reason") + "    " + Text(anomaly, "ref");
    }
    lines << "" << "所选版本的快照";
    for (const auto& row : stats.at("snapshots"))
    {
        if (Text(row, "edition_id") == edition)
        {
            const QString state = row.at("conflict") ? "分叉" : row.at("locked") ? "锁定" : "普通";
            lines << state + "    " + history::Time(row.at("created_at")) + "    " + Text(row, "id");
        }
    }
    return lines.join("\n");
}

bool Approve(QWidget& parent, const Json& preview)
{
    QMessageBox confirm(QMessageBox::Question, "确认 Git 同步", "合并所选版本的会话和快照吗？",
                        QMessageBox::Yes | QMessageBox::Cancel, &parent);
    confirm.setTextFormat(Qt::PlainText);
    QStringList changes;
    int expired = 0;
    for (const auto& change : preview.at("changes"))
    {
        const auto action = Text(change, "action");
        expired += action == "remove";
        changes << action + "    " + Text(change, "ref");
    }
    confirm.setInformativeText(QString("目标  %1\n远端版本  %2\n合并后 %3 条会话，更新 %4 个引用，其中移除 "
                                       "%5 个过期标签。\n下载到时间线，不覆盖本机存档。")
                                   .arg(Text(preview, "remote"), Text(preview, "remote_edition"))
                                   .arg(preview.at("sessions").get<int>())
                                   .arg(changes.size())
                                   .arg(expired));
    confirm.setDetailedText(changes.join("\n"));
    confirm.setDefaultButton(QMessageBox::Cancel);
    return confirm.exec() == QMessageBox::Yes;
}
} // namespace

void ManageSync(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                const std::string& edition)
{
    TaskDialog dialog(&parent);
    dialog.setWindowTitle("Git 同步");
    dialog.resize(795, 520);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    auto* header = new QHBoxLayout;
    QComboBox target, versions, tags;
    QPushButton add("添加目标"), remove("解除关联"), inspect("检查目标");
    header->addWidget(&target, 1);
    header->addWidget(&add);
    header->addWidget(&remove);
    header->addWidget(&inspect);
    layout->addLayout(header);
    QLabel status;
    status.setTextFormat(Qt::PlainText);
    status.setWordWrap(true);
    layout->addWidget(&status);
    layout->addWidget(&versions);
    QPlainTextEdit details;
    details.setReadOnly(true);
    layout->addWidget(&details, 1);
    auto* bar = new QHBoxLayout;
    QPushButton run("预览同步"), download("取回此标签"), close("关闭");
    run.setObjectName("primary");
    bar->addWidget(&tags, 1);
    bar->addWidget(&download);
    bar->addSpacing(15);
    bar->addWidget(&run);
    bar->addWidget(&close);
    layout->addLayout(bar);

    Sync service(file);
    Json targets, stats;
    auto reset = [&]
    {
        stats = nullptr;
        versions.clear();
        versions.setEnabled(false);
        run.setEnabled(false);
        download.setEnabled(false);
        tags.clear();
        const auto index = target.currentIndex();
        remove.setEnabled(index >= 0);
        inspect.setEnabled(index >= 0);
        status.setText(index >= 0 ? Text(targets.at(index), "url") : "先添加一个独立的私人 Git 数据仓库。");
        details.setPlainText(
            "先检查目标，再选择同一发行版本。其他设备上的版本需要手动关联。\n\n同步仅传输版本标识、已结束会话"
            "与已备份的存档内容。\n作品名称、快照备注、本机路径和游戏本体留在本机。");
    };
    auto reload = [&](const QString& selected = QString())
    {
        target.clear();
        if (Read(dialog, service.List(), targets))
        {
            for (const auto& remote : targets)
            {
                target.addItem(Text(remote, "name"));
            }
            if (!selected.isEmpty())
            {
                target.setCurrentText(selected);
            }
        }
        reset();
    };
    auto execute = [&](const QString& message, auto work, auto done)
    {
        dialog.setEnabled(false);
        status.setText(message);
        RunAsync(dialog, work,
                 [&, done](Result<Json> result)
                 {
                     dialog.setEnabled(true);
                     Json value;
                     if (Read(dialog, std::move(result), value))
                     {
                         done(value);
                     }
                     else
                     {
                         reset();
                     }
                 });
    };
    QObject::connect(&target, &QComboBox::currentIndexChanged, &dialog, reset);
    QObject::connect(&versions, &QComboBox::currentIndexChanged, &dialog,
                     [&]
                     {
                         tags.clear();
                         if (versions.currentIndex() < 0 || stats.is_null())
                         {
                             download.setEnabled(false);
                             run.setEnabled(false);
                             return;
                         }
                         const auto chosen = versions.currentData().toString();
                         for (const auto& row : stats.at("snapshots"))
                         {
                             if (Text(row, "edition_id") == chosen)
                             {
                                 tags.addItem(history::Time(row.at("created_at")) + "    " +
                                                  Text(row, "id").left(8),
                                              Text(row, "id"));
                             }
                         }
                         run.setEnabled(true);
                         download.setEnabled(tags.count() > 0);
                         details.setPlainText(Description(stats, chosen));
                     });
    QObject::connect(&add, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto name = Add(dialog, service);
                         if (!name.isEmpty())
                         {
                             reload(name);
                         }
                     });
    QObject::connect(
        &remove, &QPushButton::clicked, &dialog,
        [&]
        {
            if (QMessageBox::question(
                    &dialog, "解除本机关联", "解除此目标的全部本机版本关联？远端仓库和本机快照都会保留。",
                    QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
            {
                Json ignored;
                Read(dialog, service.Remove(target.currentText().toStdString(), true), ignored);
                reload();
            }
        });
    QObject::connect(
        &inspect, &QPushButton::clicked, &dialog,
        [&]
        {
            reset();
            execute(
                "正在核对远端引用和快照…",
                [=, name = target.currentText().toStdString()]
                {
                    return service.Inspect(name);
                },
                [&](const Json& data)
                {
                    stats = data;
                    const auto& remote = targets.at(target.currentIndex());
                    const auto& bindings = remote.at("bindings");
                    const auto local = QString::fromStdString(edition);
                    if (bindings.contains(edition))
                    {
                        const auto id = QString::fromStdString(bindings.at(edition).get<std::string>());
                        versions.addItem("已关联    " + id, id);
                    }
                    else
                    {
                        versions.setEnabled(true);
                        versions.addItem(stats.at("editions").contains(edition) ? "同一版本    " + local
                                                                                : "新建远端版本    " + local,
                                         local);
                        for (const auto& [id, game] : stats.at("editions").items())
                        {
                            if (id != edition)
                            {
                                const auto name = QString::fromStdString(id);
                                versions.addItem("关联现有版本    " + name, name);
                            }
                        }
                    }
                    status.setText(QString("本机版本  %1    ·    每个版本保留 %2 份普通快照")
                                       .arg(local)
                                       .arg(remote.at("keep").get<int>()));
                });
        });
    auto start = [&](bool single)
    {
        SyncRequest request;
        request.remote = target.currentText().toStdString();
        request.installation = installation;
        request.remoteEdition = versions.currentData().toString().toStdString();
        if (single)
        {
            request.tag = tags.currentData().toString().toStdString();
        }
        request.preview = true;
        execute(
            "正在预览传输…",
            [=]
            {
                return service.Run(request);
            },
            [&, request, single](const Json& preview)
            {
                const bool accepted =
                    single ? QMessageBox::question(&dialog, "取回标签", "将所选快照下载到本机时间线并锁定？",
                                                   QMessageBox::Yes | QMessageBox::Cancel,
                                                   QMessageBox::Cancel) == QMessageBox::Yes
                           : Approve(dialog, preview);
                if (!accepted)
                {
                    status.setText("已取消，没有发布或导入数据。");
                    return;
                }
                auto apply = request;
                apply.preview = false;
                apply.confirmed = true;
                execute(
                    "正在传输并复核…",
                    [=]
                    {
                        return service.Run(apply);
                    },
                    [&](const Json& result)
                    {
                        reload(target.currentText());
                        const auto& archive = result.at("archive");
                        int conflicts = 0;
                        for (const auto& row : archive.at("snapshots"))
                        {
                            if (row.at("edition_id") == result.at("remote_edition") && row.at("conflict"))
                            {
                                ++conflicts;
                            }
                        }
                        status.setText(
                            conflicts ? QString("已保留 %1 份分叉快照，请返回时间线核对。").arg(conflicts)
                                      : "已完成。请返回时间线查看，游戏目录中的存档保持原样。");
                    });
            });
    };
    QObject::connect(&run, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         start(false);
                     });
    QObject::connect(&download, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         start(true);
                     });
    QObject::connect(&close, &QPushButton::clicked, &dialog, &QDialog::accept);
    reload();
    dialog.exec();
}
