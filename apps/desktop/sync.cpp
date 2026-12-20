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
        QMessageBox::warning(&parent, "同步目标", QString::fromStdString(error->message));
        return false;
    }
    data = std::get<Json>(std::move(result));
    return true;
}

QString Add(QWidget& parent, const Sync& service)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle("添加私人同步目标");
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
    QComboBox kind, direction, scope, encrypt;
    kind.addItem("Git", "git");
    kind.addItem("本地目录", "local");
    kind.addItem("SMB 共享目录", "smb");
    kind.addItem("WebDAV", "webdav");
    kind.addItem("S3", "s3");
    kind.addItem("SFTP", "sftp");
    direction.addItem("双向", "both");
    direction.addItem("仅上传", "upload");
    direction.addItem("仅下载", "download");
    scope.addItem("会话和存档", "both");
    scope.addItem("仅会话", "sessions");
    scope.addItem("仅存档", "saves");
    encrypt.addItem("不加密", "none");
    encrypt.addItem("全部", "all");
    encrypt.addItem("存档和本体", "files");
    encrypt.addItem("仅存档", "saves");
    encrypt.addItem("仅本体", "game");
    encrypt.addItem("仅会话", "sessions");
    QLineEdit region("us-east-1"), pin, credential, key;
    credential.setPlaceholderText("系统凭据名或环境变量前缀，不要填写密码");
    pin.setPlaceholderText("SHA256 指纹的 Base64 部分");
    key.setPlaceholderText("选择 remote keygen 创建的密钥文件");
    QPushButton pick("选择文件");
    auto* keyRow = new QHBoxLayout;
    keyRow->addWidget(&key);
    keyRow->addWidget(&pick);
    QSpinBox rate;
    rate.setRange(0, 10000000);
    rate.setSpecialValueText("不限速");
    rate.setSuffix(" KiB/s");
    layout->addRow("类型", &kind);
    layout->addRow("目标名称", &name);
    layout->addRow("地址", path);
    layout->addRow("每个版本保留的普通快照", &keep);
    layout->addRow("传输方向", &direction);
    layout->addRow("常规同步", &scope);
    layout->addRow("传输速度", &rate);
    layout->addRow("S3 区域", &region);
    layout->addRow("主机指纹", &pin);
    layout->addRow("凭据名", &credential);
    layout->addRow("客户端加密", &encrypt);
    layout->addRow("本机密钥", keyRow);
    QLabel hint;
    hint.setWordWrap(true);
    layout->addRow(&hint);
    auto fields = [&]
    {
        const auto type = kind.currentData().toString();
        const bool git = type == "git", network = kind.currentIndex() >= 3;
        const bool encrypted = !git && encrypt.currentIndex() != 0;
        layout->setRowVisible(&region, type == "s3");
        layout->setRowVisible(&pin, type == "sftp");
        layout->setRowVisible(&credential, network || encrypted);
        layout->setRowVisible(&direction, !git);
        layout->setRowVisible(&scope, !git);
        layout->setRowVisible(&rate, !git);
        layout->setRowVisible(&encrypt, !git);
        layout->setRowVisible(keyRow, encrypted);
        choose.setVisible(!network);
        url.setPlaceholderText(git              ? "HTTPS、SSH 或本地裸仓库"
                               : type == "sftp" ? "sftp://主机/目录/"
                               : type == "s3"   ? "https://主机/桶/前缀/"
                               : network        ? "https://主机/目录/"
                                                : "已存在的独立目录");
        hint.setText(git ? "请使用独立的私人仓库。凭据交由系统 Git 管理。"
                         : "请使用独立目录。凭据名对应 Windows 通用凭据 AtriBox/名称，密钥密码对应 "
                           "AtriBox/名称/key。");
    };
    QObject::connect(&kind, &QComboBox::currentIndexChanged, &dialog,
                     [&]
                     {
                         keep.setValue(kind.currentIndex() ? 10 : 3);
                         fields();
                     });
    QObject::connect(&encrypt, &QComboBox::currentIndexChanged, &dialog, fields);
    QObject::connect(&pick, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto selected = QFileDialog::getOpenFileName(&dialog, "选择本地密钥文件");
                         if (!selected.isEmpty())
                         {
                             key.setText(selected);
                         }
                     });
    fields();
    QPushButton submit("确认添加");
    submit.setObjectName("primary");
    layout->addRow(&submit);
    QObject::connect(&choose, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto selected =
                             QFileDialog::getExistingDirectory(&dialog, "选择独立的同步目录");
                         if (!selected.isEmpty())
                         {
                             url.setText(selected);
                         }
                     });
    Json added;
    QObject::connect(&submit, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         RemoteOptions o;
                         o.kind = kind.currentData().toString().toStdString();
                         if (o.kind != "git")
                         {
                             o.scope = scope.currentData().toString().toStdString();
                             o.direction = direction.currentData().toString().toStdString();
                             o.limitKiB = rate.value();
                             o.encrypt = encrypt.currentData().toString().toStdString();
                             if (o.encrypt != "none")
                             {
                                 o.keyFile = key.text().toStdString();
                             }
                             if (o.kind == "s3")
                             {
                                 o.region = region.text().trimmed().toStdString();
                             }
                             if (o.kind == "sftp")
                             {
                                 o.hostKey = pin.text().trimmed().toStdString();
                             }
                             if (credential.isVisible())
                             {
                                 o.credential = credential.text().trimmed().toStdString();
                             }
                         }
                         if (Read(dialog,
                                  service.Add(name.text().trimmed().toStdString(),
                                              url.text().trimmed().toStdString(), keep.value(), true, o),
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
    if (stats.contains("batches"))
    {
        lines << QString("已发布 %1 个批次    存档合计 %2    去重后 %3")
                     .arg(stats.at("batches").get<int>())
                     .arg(bytes("logical_bytes"), bytes("unique_bytes"));
    }
    else
    {
        lines << QString("存档合计 %1    去重后 %2    可达对象 %3    本地缓存 %4")
                     .arg(bytes("logical_bytes"), bytes("unique_bytes"), bytes("reachable_bytes"),
                          bytes("cache_bytes"));
    }
    lines << QString("目标内共 %1 条会话，%2 份快照，已淘汰 %3 份。")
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
    QMessageBox confirm(QMessageBox::Question, "确认同步", "按目标设置传输所选版本吗？",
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
    if (preview.contains("transfer"))
    {
        const auto& t = preview.at("transfer");
        const auto mode = Text(preview, "direction");
        confirm.setInformativeText(
            QString("目标  %1    %2\n将上传 %3 个新块，复用 %4 个块。\n下载的存档仅进入时间线。")
                .arg(Text(preview, "remote"), mode == "both"     ? "双向"
                                              : mode == "upload" ? "仅上传"
                                                                 : "仅下载")
                .arg(t.at("uploaded_chunks").get<int>())
                .arg(t.at("reused_chunks").get<int>()));
    }
    else
    {
        confirm.setInformativeText(
            QString("目标  %1\n远端版本  %2\n合并后 %3 条会话，更新 %4 个引用，其中移除 "
                    "%5 个过期标签。\n下载到时间线，不覆盖本机存档。")
                .arg(Text(preview, "remote"), Text(preview, "remote_edition"))
                .arg(preview.at("sessions").get<int>())
                .arg(changes.size())
                .arg(expired));
    }
    confirm.setDetailedText(changes.join("\n"));
    confirm.setDefaultButton(QMessageBox::Cancel);
    return confirm.exec() == QMessageBox::Yes;
}
} // namespace

void ManageSync(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                const std::string& edition)
{
    TaskDialog dialog(&parent);
    dialog.setWindowTitle("同步目标");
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
    QWidget games;
    auto* gameBar = new QHBoxLayout(&games);
    gameBar->setContentsMargins(0, 0, 0, 0);
    QComboBox batches;
    batches.setPlaceholderText("此版本暂无本体批次");
    tags.setPlaceholderText("此版本暂无快照");
    QPushButton push("预览本体上传"), pull("导出本体");
    gameBar->addWidget(&batches, 1);
    gameBar->addWidget(&pull);
    gameBar->addWidget(&push);
    layout->addWidget(&games);
    auto* bar = new QHBoxLayout;
    QPushButton run("预览同步"), download("取回此快照"), close("关闭");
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
        games.hide();
        stats = nullptr;
        versions.clear();
        versions.setEnabled(false);
        run.setEnabled(false);
        download.setEnabled(false);
        tags.clear();
        const auto index = target.currentIndex();
        remove.setEnabled(index >= 0);
        inspect.setEnabled(index >= 0);
        status.setText(index >= 0 ? Text(targets.at(index), "url") : "先添加一个独立的私人同步目标。");
        details.setPlainText(
            "先检查目标，再选择同一发行版本。其他设备上的版本需要手动关联。\n\n常规同步仅传输版本标识、已结束"
            "会话"
            "与已备份的存档内容。\n作品名称、快照备注和本机路径留在本机。游戏本体须另行确认。");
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
    QObject::connect(
        &versions, &QComboBox::currentIndexChanged, &dialog,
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
                    tags.addItem(history::Time(row.at("created_at")) + "    " + Text(row, "id").left(8),
                                 Text(row, "id"));
                }
            }
            const auto& options = targets.at(target.currentIndex()).at("options");
            const bool receive = options.value("direction", "both") != "upload";
            games.setVisible(stats.contains("games"));
            batches.clear();
            if (stats.contains("games"))
            {
                for (const auto& row : stats.at("games"))
                {
                    if (Text(row, "edition_id") == chosen)
                    {
                        batches.addItem(QString("批次 %1   ·   %2 个文件")
                                            .arg(Text(row, "batch").left(12))
                                            .arg(row.at("files").get<int>()),
                                        Text(row, "batch"));
                    }
                }
            }
            batches.setCurrentIndex(batches.count() ? 0 : -1);
            tags.setCurrentIndex(tags.count() ? 0 : -1);
            pull.setEnabled(receive && batches.count() > 0);
            push.setEnabled(options.value("direction", "both") != "download");
            run.setEnabled(true);
            download.setEnabled(receive && options.value("scope", "both") != "sessions" && tags.count() > 0);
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
                    single ? QMessageBox::question(&dialog, "取回快照", "将所选快照下载到本机时间线并锁定？",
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
    auto gameTransfer = [&](bool send)
    {
        SyncRequest request;
        request.remote = target.currentText().toStdString();
        request.installation = installation;
        request.remoteEdition = versions.currentData().toString().toStdString();
        request.pushGame = send;
        if (!send)
        {
            request.gameBatch = batches.currentData().toString().toStdString();
            const auto folder = QFileDialog::getSaveFileName(&dialog, "指定新建目录的名称");
            if (folder.isEmpty())
            {
                return;
            }
            request.output = folder.toStdWString();
        }
        request.preview = true;
        execute(
            "正在核对游戏本体…",
            [=]
            {
                return service.Run(request);
            },
            [&, request, send](const Json& plan)
            {
                QMessageBox prompt(QMessageBox::Question, "单独传输游戏本体",
                                   QString(send ? "确认上传所列的 %1 个文件？请展开详情核对私有文件。"
                                                : "确认将 %1 个文件导出到新目录？程序不会自动启动。")
                                       .arg(plan.at("files").get<int>()),
                                   QMessageBox::Yes | QMessageBox::Cancel, &dialog);
                prompt.setDefaultButton(QMessageBox::Cancel);
                if (send)
                {
                    QStringList names;
                    for (const auto& path : plan.at("included"))
                    {
                        names << QString::fromStdString(path.get<std::string>());
                    }
                    prompt.setDetailedText(names.join("\n"));
                }
                if (prompt.exec() != QMessageBox::Yes)
                {
                    status.setText("已取消传输。");
                    return;
                }
                auto apply = request;
                apply.preview = false;
                apply.confirmed = true;
                execute(
                    "正在传输并复核游戏文件…",
                    [=]
                    {
                        return service.Run(apply);
                    },
                    [&](const Json& data)
                    {
                        reload(target.currentText());
                        status.setText(QString("本体传输完成，批次 %1").arg(Text(data, "batch").left(12)));
                    });
            });
    };
    QObject::connect(&push, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         gameTransfer(true);
                     });
    QObject::connect(&pull, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         gameTransfer(false);
                     });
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
