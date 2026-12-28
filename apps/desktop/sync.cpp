#include "sync.hpp"
#include "components/widgets.hpp"
#include "ui.hpp"

#include "application/sync.hpp"
#include "async.hpp"
#include "history.hpp"
#include "subject.hpp"
#include "task_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

using namespace atri;

QString SyncFailureText(const Sync::Json& state)
{
    const auto code = state.at("error").get<std::string>();
    return ErrorText(Error(0, code, state.value("error_message", "")));
}

QString SyncMetadataNotice(const Sync::Json& preview)
{
    if (!preview.contains("metadata_sources"))
    {
        return {};
    }
    QStringList sites;
    for (const auto& site : preview.at("metadata_sources"))
    {
        sites << SourceName(site.get<std::string>());
    }
    if (preview.value("metadata_ready", false))
    {
        return QString(Ui("\n%1 的资料已齐备，无需联网补全。",
                          "\nMetadata from %1 is complete. No lookup needed.",
                          "\n%1 の情報は取得済みです。追加の取得はありません。"))
            .arg(sites.join(" / "));
    }
    return QString(Ui("\n桌面将按条目 ID 从 %1 补全缺失资料和封面，保留本机封面。",
                      "\nThe desktop app will fetch missing details and covers by ID from %1. Local covers "
                      "are kept.",
                      "\nデスクトップで %1 から ID で資料と表紙を補完します。既存の表紙は保持します。"))
        .arg(sites.join(" / "));
}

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
        QMessageBox::warning(&parent, Ui("同步目标", "Sync targets", "同期先"), ErrorText(*error));
        return false;
    }
    data = std::get<Json>(std::move(result));
    return true;
}

QString Direction(const QString& mode)
{
    if (mode == "both")
    {
        return Ui("双向", "Both ways", "双方向");
    }
    if (mode == "upload")
    {
        return Ui("仅上传", "Upload only", "送信のみ");
    }
    if (mode == "download")
    {
        return Ui("仅下载", "Download only", "受信のみ");
    }
    return Ui("停用", "Disabled", "無効");
}

QString PolicyText(const Json& options)
{
    auto text = Direction(Text(options, "direction"));
    if (options.at("trigger") == "manual")
    {
        text += Ui(" · 手动", " · Manual", " · 手動");
    }
    else if (options.at("trigger") == "retry")
    {
        text += Ui(" · Windows 后台重试", " · Windows background retry", " · Windows 自動再試行");
    }
    else if (options.at("trigger") == "changes")
    {
        text += Ui(" · Windows 变更后同步", " · Windows sync on change", " · Windows 変更時に同期");
    }
    return text;
}

QString ScopeName(const QString& type)
{
    if (type == "sessions")
    {
        return Ui("仅会话", "Sessions only", "履歴のみ");
    }
    if (type == "saves")
    {
        return Ui("仅存档", "Saves only", "セーブのみ");
    }
    return Ui("会话和存档", "Sessions and saves", "履歴とセーブ");
}

void AddRanges(QComboBox& direction, QComboBox& scope)
{
    for (const auto* mode : {"both", "upload", "download", "disabled"})
    {
        direction.addItem(Direction(mode), mode);
    }
    for (const auto* type : {"both", "sessions", "saves"})
    {
        scope.addItem(ScopeName(type), type);
    }
}

QString TransferStatus(const Json& target)
{
    const auto time = [](const Json& epoch)
    {
        return QLocale().toString(QDateTime::fromSecsSinceEpoch(epoch.get<qint64>()), QLocale::ShortFormat);
    };
    QStringList lines;
    const auto& last = target.at("last_transfer");
    if (!last.is_null())
    {
        lines << QString(Ui("最近传输  %1  ·  %2", "Last transfer  %1  ·  %2", "前回の転送  %1  ·  %2"))
                     .arg(time(last.at("finished_at")),
                          last.at("ok") ? QString(Ui("已完成", "Completed", "完了")) : SyncFailureText(last));
    }
    const auto& pending = target.at("pending");
    lines << QString(Ui("待传输  %1", "Pending transfers  %1", "転送待ち  %1")).arg(pending.size());
    for (const auto& item : pending)
    {
        const auto mode = item.at("automatic") ? Ui("常驻后台", "Persistent worker", "常駐時に再試行")
                                               : Ui("手动处理", "Manual action", "手動で対応");
        if (item.at("attempts") == 0)
        {
            lines << QString(Ui("版本 %1  ·  已排队  ·  %2", "Edition %1  ·  Queued  ·  %2",
                                "版 %1  ·  待機中  ·  %2"))
                         .arg(Text(item, "edition_id").left(8) + " · " + Text(item, "module"), mode);
            continue;
        }
        lines << QString(Ui("版本 %1  ·  失败 %2 次  ·  %3\n%4  ·  最早重试 %5",
                            "Edition %1  ·  %2 failed attempts  ·  %3\n%4  ·  Retry after %5",
                            "版 %1  ·  失敗 %2 回  ·  %3\n%4  ·  再試行可能 %5"))
                     .arg(Text(item, "edition_id").left(8) + " · " + Text(item, "module"))
                     .arg(item.at("attempts").get<qint64>())
                     .arg(SyncFailureText(item), mode, time(item.at("retry_after")));
    }
    return lines.join("\n\n");
}

QString EncryptionText(const QString& mode)
{
    if (mode == "library" || mode.endsWith(",library"))
    {
        const QString library =
            Ui("个人资料、封面和截图", "Library, covers and screenshots", "個人情報、表紙と画像");
        if (mode == "library")
        {
            return library;
        }
        const auto base = mode.chopped(8);
        const QString other = base == "sessions" ? Ui("会话", "Sessions", "履歴")
                              : base == "saves"  ? Ui("存档", "Saves", "セーブ")
                              : base == "game"   ? Ui("本体", "Game files", "本体")
                                                 : EncryptionText(base);
        return other + " + " + library;
    }
    if (mode == "none")
    {
        return Ui("不加密", "None", "なし");
    }
    if (mode == "saves")
    {
        return Ui("仅存档", "Saves only", "セーブのみ");
    }
    if (mode == "sessions")
    {
        return Ui("仅会话", "Sessions only", "履歴のみ");
    }
    if (mode == "sessions,saves")
    {
        return Ui("会话和存档", "Sessions and saves", "履歴とセーブ");
    }
    if (mode == "game")
    {
        return Ui("仅本体", "Game only", "本体のみ");
    }
    if (mode == "files")
    {
        return Ui("存档和本体", "Saves and game", "セーブと本体");
    }
    return Ui("全部（含个人资料、封面和截图）", "All, including library, covers and screenshots",
              "すべて（個人情報、表紙と画像を含む）");
}

struct PolicyFields
{
    QSpinBox keep;
    QComboBox direction, scope, trigger;

    explicit PolicyFields(QFormLayout& form)
    {
        keep.setRange(1, 10000);
        keep.setValue(3);
        AddRanges(direction, scope);
        trigger.setObjectName("syncTrigger");
        trigger.addItem(Ui("允许手动批量重试", "Allow manual batch retries", "手動で一括再試行"), "normal");
        trigger.addItem(Ui("仅指名本目标时重试", "Only when selected", "指定時のみ再試行"), "manual");
        trigger.addItem(Ui("Windows 常驻后台重试已绑定版本", "Windows worker retries linked editions",
                           "Windows 常駐時に連携済みの版を再試行"),
                        "retry");
        trigger.addItem(Ui("Windows 常驻后台按事件同步", "Windows worker syncs on events",
                           "Windows 常駐時にイベントで同期"),
                        "changes");
        form.addRow(Ui("每个版本保留的自动快照", "Auto snapshots per edition", "各版の自動保存の保持数"),
                    &keep);
        form.addRow(Ui("传输方向", "Direction", "方向"), &direction);
        form.addRow(Ui("常规同步", "Regular sync", "通常同期"), &scope);
        form.addRow(Ui("同步时机", "When to sync", "同期のタイミング"), &trigger);
    }

    template <typename Settings> void Apply(Settings& settings) const
    {
        settings.scope = scope.currentData().toString().toStdString();
        settings.direction = direction.currentData().toString().toStdString();
        settings.trigger = trigger.currentData().toString().toStdString();
    }
};

void Configure(QWidget& parent, const Sync& service, const Json& target)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle(
        QString(Ui("同步策略 · %1", "Sync settings · %1", "同期設定 · %1")).arg(Text(target, "name")));
    auto* form = new QFormLayout(&dialog);
    PolicyFields fields(*form);
    const auto& options = target.at("options");
    fields.keep.setValue(target.at("keep").get<int>());
    fields.direction.setCurrentIndex(fields.direction.findData(Text(options, "direction")));
    fields.scope.setCurrentIndex(fields.scope.findData(Text(options, "scope")));
    fields.trigger.setCurrentIndex(fields.trigger.findData(Text(options, "trigger")));
    QComboBox changes, exitGame, startup, shutdown, interval;
    const auto event = [&](QComboBox& box, const char* key, const char* title)
    {
        box.addItem(Ui("不触发", "Off", "オフ"), "off");
        box.addItem(Ui("游戏时间", "Playtime", "プレイ時間"), "sessions");
        box.addItem(Ui("游戏存档", "Saves", "セーブ"), "saves");
        box.addItem(Ui("时间和存档", "Both", "両方"), "both");
        box.setCurrentIndex(box.findData(Text(options, key)));
        form->addRow(title, &box);
    };
    event(changes, "changes", Ui("会话或快照变化", "Record changes", "記録の変更時"));
    event(exitGame, "game_exit", Ui("游戏退出", "Game exit", "ゲーム終了時"));
    event(startup, "startup",
          Ui("启动时下载时间 / 检查存档", "Startup download / save check", "起動時の受信・確認"));
    event(shutdown, "shutdown", Ui("退出 ATRIBOX", "Exit ATRIBOX", "ATRIBOX 終了時"));
    event(interval, "interval", Ui("定时同步", "Scheduled sync", "定期同期"));
    QSpinBox minutes;
    minutes.setRange(1, 10080);
    minutes.setValue(options.at("minutes").get<int>());
    form->addRow(Ui("间隔（分钟）", "Interval (minutes)", "間隔（分）"), &minutes);
    const auto toggle = [&]
    {
        const bool enabled = fields.trigger.currentData() == "changes";
        for (auto* box : {&changes, &exitGame, &startup, &shutdown, &interval})
        {
            box->setEnabled(enabled);
        }
        minutes.setEnabled(enabled && interval.currentData() != "off");
    };
    QObject::connect(&fields.trigger, &QComboBox::currentIndexChanged, &dialog, toggle);
    QObject::connect(&interval, &QComboBox::currentIndexChanged, &dialog, toggle);
    toggle();
    QLabel note(
        Ui("保留数在下次上传存档时生效。锁定、手动和分叉快照另计。",
           "Retention applies on the next save upload. Locked, manual and forked snapshots are extra.",
           "次回送信時に保持数を適用します。ロック、手動、分岐の保存は対象外です。"));
    desktop::SetupMessage(note, desktop::TextRole::Caption);
    form->addRow(&note);
    QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons.button(QDialogButtonBox::Save)->setText(Ui("保存", "Save", "保存"));
    buttons.button(QDialogButtonBox::Cancel)->setText(Ui("取消", "Cancel", "キャンセル"));
    form->addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    if (dialog.exec() == QDialog::Accepted)
    {
        RemotePolicy policy;
        fields.Apply(policy);
        policy.keep = fields.keep.value();
        policy.schedule.changes = changes.currentData().toString().toStdString();
        policy.schedule.gameExit = exitGame.currentData().toString().toStdString();
        policy.schedule.startup = startup.currentData().toString().toStdString();
        policy.schedule.shutdown = shutdown.currentData().toString().toStdString();
        policy.schedule.interval = interval.currentData().toString().toStdString();
        policy.schedule.minutes = minutes.value();
        policy.expectedPolicy = target.at("policy_state").get<std::string>();
        Json updated;
        Read(parent, service.Configure(target.at("name"), policy, true), updated);
    }
}

QString Add(QWidget& parent, const Sync& service, int provider = 0)
{
    TaskDialog dialog(&parent);
    dialog.setWindowTitle(Ui("添加私人同步目标", "Add private target", "専用の同期先を追加"));
    dialog.resize(600, 240);
    auto* layout = new QFormLayout(&dialog);
    QLineEdit name, url;
    url.setPlaceholderText(Ui("HTTPS、SSH 地址或本地裸仓库绝对路径",
                              "HTTPS, SSH or absolute path to a bare repository",
                              "HTTPS、SSH またはベアリポジトリの絶対パス"));
    auto* path = new QHBoxLayout;
    QPushButton choose(Ui("选择目录", "Choose folder", "フォルダー選択"));
    path->addWidget(&url);
    path->addWidget(&choose);
    QComboBox kind, encrypt;
    QCheckBox protectLibrary(Ui("加密个人资料、笔记、封面和截图",
                                "Encrypt library data, notes, covers and screenshots",
                                "個人情報、メモ、表紙と画像を暗号化"));
    SyncProviders(kind);
    encrypt.setPlaceholderText(Ui("请选择加密范围", "Select encryption scope", "暗号化範囲を選択"));
    auto encryptionChoices = [&]
    {
        const QSignalBlocker guard(encrypt);
        const auto selection = encrypt.count() ? encrypt.currentData().toString() : QString("none");
        encrypt.clear();
        QStringList modes = {"none", "saves", "sessions", "sessions,saves"};
        if (kind.currentData() != "git")
        {
            modes << "all" << "files" << "game";
        }
        for (const auto& mode : modes)
        {
            encrypt.addItem(EncryptionText(mode), mode);
        }
        // 切换目标类型后，原来的加密范围不可用时必须重新选择，避免静默降为明文。
        encrypt.setCurrentIndex(encrypt.findData(selection));
    };
    QLineEdit region("us-east-1"), pin, credential, key;
    credential.setPlaceholderText(Ui("系统凭据名或环境变量前缀，不要填写密码",
                                     "Credential name or environment prefix. Never enter passwords.",
                                     "資格情報名または環境変数の接頭辞。パスワードは入力しないでください。"));
    pin.setPlaceholderText(
        Ui("SHA256 指纹的 Base64 部分", "Base64 portion of SHA256 fingerprint", "SHA256 指紋の Base64 部分"));
    key.setPlaceholderText(Ui("选择 remote keygen 创建的密钥文件", "Key file created by remote keygen",
                              "remote keygen で作成した鍵"));
    QPushButton pick(Ui("选择文件", "Choose file", "ファイル選択"));
    auto* keyRow = new QHBoxLayout;
    keyRow->addWidget(&key);
    keyRow->addWidget(&pick);
    QSpinBox rate;
    rate.setRange(0, 10000000);
    rate.setSpecialValueText(Ui("不限速", "Unlimited", "制限なし"));
    rate.setSuffix(" KiB/s");
    layout->addRow(Ui("类型", "Type", "種類"), &kind);
    layout->addRow(Ui("目标名称", "Target name", "名前"), &name);
    layout->addRow(Ui("地址", "Address", "アドレス"), path);
    PolicyFields policy(*layout);
    policy.scope.setCurrentIndex(policy.scope.findData("sessions"));
    layout->addRow(Ui("传输速度", "Rate", "転送速度"), &rate);
    layout->addRow(Ui("S3 区域", "S3 region", "S3 リージョン"), &region);
    layout->addRow(Ui("主机指纹", "Host key", "ホスト鍵"), &pin);
    layout->addRow(Ui("凭据名", "Credential", "資格情報名"), &credential);
    layout->addRow(Ui("客户端加密", "Encryption", "暗号化"), &encrypt);
    layout->addRow(&protectLibrary);
    layout->addRow(Ui("本机密钥", "Local key", "ローカル鍵"), keyRow);
    QLabel hint;
    desktop::SetupMessage(hint, desktop::TextRole::Caption);
    layout->addRow(&hint);
    QPushButton submit(Ui("确认添加", "Confirm", "追加"));
    submit.setObjectName("primary");
    SetRole(submit, desktop::ButtonRole::Primary);
    QPushButton probe(Ui("测试连接", "Test connection", "接続テスト"));
    probe.setObjectName("testConnection");
    layout->addRow(&probe, &submit);
    auto fields = [&]
    {
        const auto type = kind.currentData().toString();
        const bool git = type == "git", network = !git && type != "local" && type != "smb";
        const bool github = kind.currentText() == "GitHub";
        const bool all = encrypt.currentData() == "all";
        layout->setRowVisible(&protectLibrary, !git && !all);
        const bool encrypted = encrypt.currentIndex() > 0 || (!git && protectLibrary.isChecked());
        submit.setEnabled(encrypt.currentIndex() >= 0);
        probe.setEnabled(submit.isEnabled());
        layout->setRowVisible(&region, type == "s3");
        layout->setRowVisible(&pin, type == "sftp");
        layout->setRowVisible(&credential, network || encrypted);
        layout->setRowVisible(&rate, !git);
        layout->setRowVisible(keyRow, encrypted);
        choose.setVisible(!network && !github);
        url.setPlaceholderText(
            github           ? Ui("所有者/仓库名", "owner/repository", "所有者/リポジトリ")
            : git            ? Ui("HTTPS、SSH 或本地裸仓库", "HTTPS, SSH or local bare repository",
                                  "HTTPS、SSH またはベアリポジトリ")
            : type == "sftp" ? Ui("sftp://主机/目录/", "sftp://host/path/", "sftp://host/path/")
            : type == "s3"
                ? Ui("https://主机/桶/前缀/", "https://host/bucket/prefix/", "https://host/bucket/prefix/")
            : network ? Ui("https://主机/目录/", "https://host/path/", "https://host/path/")
                      : Ui("已存在的独立目录", "Existing dedicated folder", "既存の専用フォルダー"));
        if (git)
        {
            QString text =
                Ui("请使用独立的私人仓库。GitHub HTTPS 优先使用 GitHub CLI（gh auth "
                   "login），其他地址使用系统 Git。作品身份仍可读。",
                   "Use a dedicated private repository. GitHub HTTPS prefers GitHub CLI (gh auth login). "
                   "Other addresses use system Git. Work identities remain readable.",
                   "専用の非公開リポジトリを使用してください。GitHub HTTPS は GitHub CLI（gh auth "
                   "login）を優先し、他のアドレスはシステムの Git を使用します。作品情報は平文です。");
            if (encrypted)
            {
                if (encrypt.currentData() == "saves")
                {
                    text += Ui(" 保护存档文件与清单，会话仍可读。",
                               " Save files and manifests are protected. Sessions remain readable.",
                               " セーブと一覧を暗号化します。履歴は平文です。");
                }
                else if (encrypt.currentData() == "sessions")
                {
                    text += Ui(" 存档仍可读。", " Save files remain readable.", " セーブは平文です。");
                }
                text += Ui(" 凭据名只用于解锁密钥。请另存恢复文件。",
                           " The credential name unlocks the key. Keep the recovery file separately.",
                           " 資格情報名は鍵の解除用です。復旧ファイルを別に保管してください。");
            }
            hint.setText(text);
            return;
        }
#ifdef Q_OS_WIN
        hint.setText(Ui("请使用独立目录。凭据名对应 Windows 通用凭据 AtriBox/名称，密钥密码对应 "
                        "AtriBox/名称/key。",
                        "Use a dedicated folder. Windows credentials use AtriBox/name and "
                        "AtriBox/name/key for the key passphrase.",
                        "専用フォルダーを使用してください。Windows 資格情報は "
                        "AtriBox/名前、鍵のパスワードは AtriBox/名前/key です。"));
#else
        hint.setText(Ui("请使用独立目录。从环境变量 ATRIBOX_名称_USER、ATRIBOX_名称_SECRET 和 "
                        "ATRIBOX_名称_PASSWORD 读取用户名、凭据和密钥密码。",
                        "Use a dedicated folder. Set ATRIBOX_name_USER, ATRIBOX_name_SECRET and "
                        "ATRIBOX_name_PASSWORD for the user, credential and key passphrase.",
                        "専用フォルダーを使用してください。環境変数 ATRIBOX_名前_USER、ATRIBOX_名前_SECRET、"
                        "ATRIBOX_名前_PASSWORD でユーザー名、認証情報、鍵のパスワードを設定します。"));
#endif
    };
    QObject::connect(&kind, &QComboBox::currentIndexChanged, &dialog,
                     [&]
                     {
                         policy.keep.setValue(kind.currentData() == "git" ? 3 : 10);
                         encryptionChoices();
                         fields();
                     });
    QObject::connect(&encrypt, &QComboBox::currentIndexChanged, &dialog, fields);
    QObject::connect(&protectLibrary, &QCheckBox::toggled, &dialog, fields);
    QObject::connect(&pick, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto selected = QFileDialog::getOpenFileName(
                             &dialog, Ui("选择本地密钥文件", "Choose local key", "鍵を選択"));
                         if (!selected.isEmpty())
                         {
                             key.setText(selected);
                         }
                     });
    kind.setCurrentIndex(provider);
    encryptionChoices();
    fields();
    QObject::connect(&choose, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto selected = QFileDialog::getExistingDirectory(
                             &dialog,
                             Ui("选择独立的同步目录", "Choose dedicated folder", "専用フォルダー選択"));
                         if (!selected.isEmpty())
                         {
                             url.setText(selected);
                         }
                     });
    Json added;
    const auto submitTarget = [&](bool check)
    {
        auto address = url.text().trimmed();
        if (kind.currentText() == "GitHub")
        {
            static const QRegularExpression pattern("^[a-zA-Z0-9_-]+/[a-zA-Z0-9._-]+$");
            if (!pattern.match(address).hasMatch() || address.endsWith("/.") || address.endsWith("/.."))
            {
                QMessageBox::warning(&dialog, brandName, url.placeholderText());
                return;
            }
            if (!address.endsWith(".git"))
            {
                address += ".git";
            }
            address.prepend("https://github.com/");
        }
        RemoteOptions o;
        o.kind = kind.currentData().toString().toStdString();
        o.encrypt = encrypt.currentData().toString().toStdString();
        if (o.kind != "git" && o.encrypt != "all" && protectLibrary.isChecked())
        {
            o.encrypt = o.encrypt == "none" ? "library" : o.encrypt + ",library";
        }
        if (o.encrypt != "none")
        {
            o.keyFile = key.text().toStdString();
        }
        if (credential.isVisible())
        {
            o.credential = credential.text().trimmed().toStdString();
        }
        policy.Apply(o);
        if (o.kind != "git")
        {
            o.limitKiB = rate.value();
            if (o.kind == "s3")
            {
                o.region = region.text().trimmed().toStdString();
            }
            if (o.kind == "sftp")
            {
                o.hostKey = pin.text().trimmed().toStdString();
            }
        }
        if (check)
        {
            // 复用同一份地址、策略和凭据解析，在隔离档案检查远端，不向当前档案注册试验目标。
            dialog.setEnabled(false);
            RunAsync(
                dialog,
                [o, address, keep = policy.keep.value()]() -> Result<Json>
                {
                    QTemporaryDir folder;
                    if (!folder.isValid())
                    {
                        return Error(9, "IO_ERROR", "无法创建临时目录");
                    }
                    const Sync test(FilePath(folder.filePath("atri.db")));
                    const auto configured = test.Add("test", address.toStdString(), keep, true, o);
                    if (const auto* error = std::get_if<Error>(&configured))
                    {
                        return *error;
                    }
                    return test.Inspect("test");
                },
                [&dialog](const Result<Json>& result)
                {
                    dialog.setEnabled(true);
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        QMessageBox::warning(&dialog, brandName, ErrorText(*error));
                        return;
                    }
                    QMessageBox::information(&dialog, brandName,
                                             Ui("远端读取成功，尚未同步。",
                                                "Remote read succeeded. Nothing synced.",
                                                "読み取り成功。同期はまだです。"));
                });
            return;
        }
        if (Read(dialog,
                 service.Add(name.text().trimmed().toStdString(), address.toStdString(), policy.keep.value(),
                             true, o),
                 added))
        {
            dialog.accept();
        }
    };
    QObject::connect(&submit, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         submitTarget(false);
                     });
    QObject::connect(&probe, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         submitTarget(true);
                     });
    return dialog.exec() == QDialog::Accepted ? Text(added, "name") : QString();
}

QString Description(const Json& stats, const QString& edition)
{
    QStringList lines;
    auto size = [](const Json& row, const char* key)
    {
        return QLocale().formattedDataSize(row.at(key).get<qint64>());
    };
    auto bytes = [&](const char* key)
    {
        return size(stats, key);
    };
    auto storage = [&](const Json& row)
    {
        lines << QString(Ui("存档 %1    文件去重 %2    分块去重 %3",
                            "Saves %1    Unique files %2    Unique chunks %3",
                            "セーブ %1    固有ファイル %2    固有チャンク %3"))
                     .arg(size(row, "logical_bytes"), size(row, "unique_bytes"),
                          size(row, "save_chunk_bytes"));
        lines << QString(Ui("本体 %1    文件去重 %2    分块去重 %3",
                            "Game files %1    Unique files %2    Unique chunks %3",
                            "本体 %1    固有ファイル %2    固有チャンク %3"))
                     .arg(size(row, "game_bytes"), size(row, "game_unique_bytes"),
                          size(row, "game_chunk_bytes"));
    };
    if (stats.contains("batches"))
    {
        lines << QString(Ui("已发布 %1 个批次    本地缓存 %2", "%1 batches    Local cache %2",
                            "%1 バッチ    キャッシュ %2"))
                     .arg(stats.at("batches").get<int>())
                     .arg(bytes("cache_bytes"));
        storage(stats);
    }
    else
    {
        lines << QString(Ui("存档合计 %1    去重后 %2    可达对象 %3    本地缓存 %4",
                            "Saves %1    Unique %2    Reachable %3    Local cache %4",
                            "セーブ %1    重複除外 %2    到達可能 %3    キャッシュ %4"))
                     .arg(bytes("logical_bytes"), bytes("unique_bytes"), bytes("reachable_bytes"),
                          bytes("cache_bytes"));
    }
    lines << QString(Ui("目标内共 %1 条会话，%2 份快照，已淘汰 %3 份。",
                        "%1 sessions, %2 snapshots, %3 expired.", "履歴 %1 件、保存 %2 件、期限切れ %3 件。"))
                 .arg(stats.at("sessions").get<int>())
                 .arg(stats.at("snapshots").size())
                 .arg(stats.at("expired").size());
    const auto key = edition.toStdString();
    if (stats.contains("scopes") && stats.at("scopes").contains(key))
    {
        const auto& scope = stats.at("scopes").at(key);
        lines << QString(Ui("所选版本合计 %1    去重后 %2    可达对象 %3",
                            "Edition total %1    Unique %2    Reachable %3",
                            "選択した版の合計 %1    重複除外 %2    到達可能 %3"))
                     .arg(QLocale().formattedDataSize(scope.at("logical_bytes").get<qint64>()),
                          QLocale().formattedDataSize(scope.at("unique_bytes").get<qint64>()),
                          QLocale().formattedDataSize(scope.at("reachable_bytes").get<qint64>()));
    }
    if (stats.contains("remote_physical_bytes") && stats.at("remote_physical_bytes").is_null())
    {
        lines << Ui("托管端实际占用未知。", "Remote physical size is unknown.",
                    "リモートの実使用量は不明です。");
    }
    if (stats.at("editions").contains(key))
    {
        const auto owner = stats.at("editions").at(key).get<std::string>();
        const auto id = stats.at("canonical_games").at(owner).get<std::string>();
        const auto& time = stats.at("playtime").at(id);
        lines << QString(Ui("%1  ·  %2 条有效会话  ·  %3 小时", "%1  ·  %2 sessions  ·  %3 hours",
                            "%1  ·  %2 件  ·  %3 時間"))
                     .arg(Text(stats.at("identities").at(id), "title"))
                     .arg(time.at("sessions").get<qint64>())
                     .arg(QLocale().toString(time.at("elapsed_ms").get<qint64>() / 3600000.0, 'f', 2));
        const auto& usage = stats.at("game_storage").at(id);
        if (usage.contains("game_bytes"))
        {
            storage(usage);
        }
        else
        {
            lines << QString(Ui("作品存档 %1    去重后 %2    可达对象 %3",
                                "Game saves %1    Unique %2    Reachable %3",
                                "作品のセーブ %1    重複除外 %2    到達可能 %3"))
                         .arg(size(usage, "logical_bytes"), size(usage, "unique_bytes"),
                              size(usage, "reachable_bytes"));
        }
    }
    for (const auto& anomaly : stats.at("anomalies"))
    {
        lines << Text(anomaly, "reason") + "    " + Text(anomaly, "ref");
    }
    lines << "" << Ui("所选版本的快照", "Edition snapshots", "選択した版の保存データ");
    for (const auto& row : stats.at("snapshots"))
    {
        if (Text(row, "edition_id") == edition)
        {
            const QString state = row.at("conflict") ? Ui("分叉", "Fork", "分岐")
                                  : row.at("locked") ? Ui("锁定", "Locked", "ロック")
                                                     : Ui("普通", "Regular", "通常");
            lines << state + "    " + history::Time(row.at("created_at")) + "    " + Text(row, "id");
        }
    }
    return lines.join("\n");
}

bool ApproveCleanup(QWidget& parent, const Json& preview)
{
    QMessageBox confirm(
        QMessageBox::Question, Ui("清理 Git 历史", "Clean Git history", "Git 履歴の整理"),
        QString(Ui("从 %1 移除 %2 个过期快照标签？", "Remove %2 expired snapshot tags from %1?",
                   "%1 から期限切れのタグ %2 件を削除しますか？"))
            .arg(Text(preview, "remote"))
            .arg(preview.at("remove").size()),
        QMessageBox::Yes | QMessageBox::Cancel, &parent);
    confirm.setTextFormat(Qt::PlainText);
    confirm.setDefaultButton(QMessageBox::Cancel);
    confirm.setInformativeText(
        QString(Ui("远端版本 %1\n目标可达对象 %2 → %3。托管端实际回收量未知。本机快照保持不变。",
                   "Remote edition %1\nReachable objects %2 → %3. Remote space reclaimed is unknown. Local "
                   "snapshots are unchanged.",
                   "リモート版 %1\n到達可能なオブジェクト %2 → "
                   "%3。実際の解放容量は不明です。ローカルの保存は変更しません。"))
            .arg(Text(preview, "remote_edition"),
                 QLocale().formattedDataSize(preview.at("reachable_bytes_before").get<qint64>()),
                 QLocale().formattedDataSize(preview.at("reachable_bytes_after").get<qint64>())));
    QStringList ids;
    for (const auto& id : preview.at("remove"))
    {
        ids << QString::fromStdString(id.get<std::string>());
    }
    confirm.setDetailedText(ids.join("\n"));
    return confirm.exec() == QMessageBox::Yes;
}

} // namespace

QString SyncRouteLabel(const Json& options)
{
    auto text = PolicyText(options);
    if (options.at("trigger") == "inherit")
    {
        text += Ui(" · 跟随目标", " · As target", " · 同期先に従う");
    }
    return text + " · " + ScopeName(Text(options, "scope"));
}

void SyncProviders(QComboBox& kind)
{
    kind.addItem("Git", "git");
    kind.addItem(Ui("本地目录", "Local folder", "ローカル"), "local");
    kind.addItem(Ui("SMB 共享目录", "SMB share", "SMB 共有"), "smb");
    kind.addItem("WebDAV", "webdav");
    kind.addItem("S3", "s3");
    kind.addItem("SFTP", "sftp");
    kind.addItem("GitHub", "git");
}

QString AddSyncTarget(QWidget& parent, const Sync& service, int provider)
{
    return Add(parent, service, provider);
}

void ConfigureSyncTarget(QWidget& parent, const Sync& service, const Sync::Json& target)
{
    Configure(parent, service, target);
}

void EditSyncRoutes(QWidget& parent, const std::filesystem::path& file, const std::vector<std::string>& games,
                    const std::string& selected)
{
    Sync service(file);
    Json targets;
    if (!Read(parent, service.List(), targets))
    {
        return;
    }
    QDialog dialog(&parent);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("作品同步策略", "Game sync settings", "作品ごとの同期設定"));
    dialog.resize(1020, 490);
    QVBoxLayout layout(&dialog);
    QLabel hint(
        Ui("仅限制所选作品的会话和存档。目标与作品允许的范围没有交集时停用同步。修改后已有待办转为手动。",
           "Limit sessions and saves for the selected games. Incompatible settings disable sync. Existing "
           "transfers switch to manual after changes.",
           "選択した作品の履歴とセーブを制限します。許可範囲が重ならない場合は同期を停止し、変更後は待機中の"
           "転送を手動にします。"));
    desktop::SetupMessage(hint, desktop::TextRole::Caption);
    layout.addWidget(&hint);
    QFormLayout form;
    QComboBox target, direction, scope, trigger;
    target.setObjectName("routeTarget");
    target.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    target.setMinimumContentsLength(12);
    for (const auto& remote : targets)
    {
        if (selected.empty() || remote.at("name") == selected)
        {
            target.addItem(Text(remote, "name") + "    ·    " + SyncRouteLabel(remote.at("options")),
                           Text(remote, "name"));
        }
    }
    if (!target.count())
    {
        QMessageBox::information(
            &parent, dialog.windowTitle(),
            Ui("请先添加同步目标。", "Add a sync target first.", "先に同期先を追加してください。"));
        return;
    }
    form.addRow(Ui("同步目标", "Target", "同期先"), &target);
    direction.setObjectName("routeDirection");
    scope.setObjectName("routeScope");
    trigger.setObjectName("routeTrigger");
    for (auto* box : {&direction, &scope, &trigger})
    {
        box->addItem(Ui("保持原值", "No change", "変更しない"), "");
    }
    AddRanges(direction, scope);
    trigger.addItem(Ui("跟随目标", "Follow target", "同期先に従う"), "inherit");
    trigger.addItem(Ui("仅手动", "Manual only", "手動のみ"), "manual");
    QHBoxLayout fields;
    fields.addWidget(&direction);
    fields.addWidget(&scope);
    fields.addWidget(&trigger);
    form.addRow(Ui("方向、范围和时机", "Direction, scope and timing", "方向・範囲・時機"), &fields);
    layout.addLayout(&form);
    QTableWidget table(0, 3);
    table.setObjectName("routeRows");
    table.setHorizontalHeaderLabels(QStringList()
                                    << Ui("作品", "Game", "作品")
                                    << Ui("作品设置（原值 → 新值）", "Game settings (before → after)",
                                          "作品設定（変更前 → 変更後）")
                                    << Ui("实际范围（原值 → 新值）", "Effective scope (before → after)",
                                          "適用範囲（変更前 → 変更後）"));
    table.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setWordWrap(true);
    layout.addWidget(&table);
    QHBoxLayout buttons;
    QLabel summary;
    desktop::SetupMessage(summary);
    QPushButton preview(Ui("预览差异", "Preview changes", "変更を確認")),
        apply(Ui("确认修改", "Apply changes", "変更を適用")), close(Ui("关闭", "Close", "閉じる"));
    preview.setObjectName("previewRoutes");
    apply.setObjectName("applyRoutes");
    apply.setAutoDefault(false);
    close.setDefault(true);
    buttons.addWidget(&summary, 1);
    buttons.addWidget(&preview);
    buttons.addWidget(&apply);
    buttons.addWidget(&close);
    layout.addLayout(&buttons);
    RouteChange edit;
    edit.games = games;
    auto invalidate = [&]
    {
        apply.setEnabled(false);
        table.setRowCount(0);
        summary.clear();
        edit.expectedState.clear();
    };
    auto review = [&]
    {
        invalidate();
        edit.remote = target.currentData().toString().toStdString();
        edit.direction = direction.currentData().toString().toStdString();
        edit.scope = scope.currentData().toString().toStdString();
        edit.trigger = trigger.currentData().toString().toStdString();
        edit.preview = true;
        edit.confirmed = false;
        Json plan;
        if (!Read(dialog, service.Route(edit), plan))
        {
            return;
        }
        edit.expectedState = plan.at("route_state").get<std::string>();
        const auto& rows = plan.at("items");
        table.setRowCount(int(rows.size()));
        auto compare = [](const Json& before, const Json& after)
        {
            const auto text = SyncRouteLabel(before);
            return before == after ? text : text + "\n→ " + SyncRouteLabel(after);
        };
        for (int i = 0; i < table.rowCount(); ++i)
        {
            const auto& row = rows.at(i);
            const auto id = Text(row, "game_id");
            auto* title = new QTableWidgetItem(Text(row, "title") + "  ·  " + id.left(8));
            title->setToolTip(id);
            table.setItem(i, 0, title);
            table.setItem(i, 1, new QTableWidgetItem(compare(row.at("before"), row.at("after"))));
            table.setItem(
                i, 2, new QTableWidgetItem(compare(row.at("effective_before"), row.at("effective_after"))));
        }
        table.resizeRowsToContents();
        const auto changed = plan.at("changed").get<int>();
        summary.setText(QString(Ui("将修改 %1 / %2 部作品", "Changing %1 of %2 games", "%2 件中 %1 件を変更"))
                            .arg(changed)
                            .arg(rows.size()));
        apply.setEnabled(changed > 0);
    };
    for (auto* box : {&target, &direction, &scope, &trigger})
    {
        QObject::connect(box, &QComboBox::currentIndexChanged, &dialog, invalidate);
    }
    QObject::connect(&preview, &QPushButton::clicked, &dialog, review);
    QObject::connect(&apply, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         edit.confirmed = true;
                         edit.preview = false;
                         Json result;
                         apply.setEnabled(false);
                         if (Read(dialog, service.Route(edit), result))
                         {
                             summary.setText(
                                 QString(Ui("已保存 %1 部作品的同步策略", "Saved settings for %1 games",
                                            "%1 件の同期設定を保存しました"))
                                     .arg(result.at("changed").get<int>()));
                         }
                         else
                         {
                             invalidate();
                         }
                     });
    QObject::connect(&close, &QPushButton::clicked, &dialog, &QDialog::reject);
    review();
    dialog.exec();
}

void ManageSync(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                const std::string& edition, const std::string& gameId, const std::string& selectedTarget,
                const std::string& selectedModules, const std::string& selectedSnapshot)
{
    TaskDialog dialog(&parent);
    const bool importing = installation.empty();
    dialog.setWindowTitle(importing
                              ? Ui("从同步目标导入作品", "Import from sync target", "同期先から作品を追加")
                              : Ui("同步目标", "Sync targets", "同期先"));
    dialog.resize(795, 520);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    auto* header = new QHBoxLayout;
    QComboBox target, versions, tags;
    QPushButton add(Ui("添加目标", "Add target", "同期先追加")), remove(Ui("解除关联", "Unlink", "連携解除")),
        inspect(Ui("检查目标", "Inspect", "確認")), configure(Ui("同步策略", "Sync settings", "同期設定"));
    header->addWidget(&target, 1);
    header->addWidget(&add);
    header->addWidget(&configure);
    QPushButton queue(Ui("传输记录", "Transfers", "転送状況"));
    queue.setObjectName("transferStatus");
    header->addWidget(&queue);
    SetRole(remove, desktop::ButtonRole::Destructive);
    header->addWidget(&remove);
    header->addWidget(&inspect);
    layout->addLayout(header);
    QLabel status;
    desktop::SetupMessage(status);
    auto* info = new QHBoxLayout;
    QPushButton route(Ui("作品同步策略…", "Game sync settings…", "作品の同期設定…"));
    route.setObjectName("editRoute");
    info->addWidget(&status, 1);
    info->addWidget(&route);
    layout->addLayout(info);
    auto* selection = new QHBoxLayout;
    QComboBox modules;
    AddSyncModules(modules);
    modules.setVisible(!importing);
    selection->addWidget(&modules);
    selection->addWidget(&versions, 1);
    layout->addLayout(selection);
    QPlainTextEdit details;
    details.setReadOnly(true);
    layout->addWidget(&details, 1);
    QWidget games;
    auto* gameBar = new QHBoxLayout(&games);
    gameBar->setContentsMargins(0, 0, 0, 0);
    QComboBox batches;
    batches.setPlaceholderText(Ui("此版本暂无本体批次", "No game batches", "本体バッチなし"));
    tags.setPlaceholderText(Ui("此版本暂无快照", "No snapshots", "保存なし"));
    QPushButton push(Ui("预览本体上传", "Preview upload", "送信プレビュー")),
        pull(Ui("导出本体", "Export game", "本体書き出し"));
    gameBar->addWidget(&batches, 1);
    gameBar->addWidget(&pull);
#ifdef _WIN32
    QPushButton restore(Ui("原地恢复…", "Restore in place…", "本体を復元…"));
    restore.setObjectName("restoreGame");
    gameBar->addWidget(&restore);
#endif
    gameBar->addWidget(&push);
    layout->addWidget(&games);
    auto* bar = new QHBoxLayout;
    QPushButton library(Ui("个人游戏库…", "Personal library…", "個人ライブラリ…"));
    QPushButton run(Ui("预览同步", "Preview sync", "同期プレビュー")),
        clean(Ui("预览清理", "Preview cleanup", "整理を確認")),
        download(Ui("取回此快照", "Get snapshot", "取得")), close(Ui("关闭", "Close", "閉じる"));
    if (importing)
    {
        tags.hide();
        download.hide();
        run.setText(Ui("预览导入", "Preview import", "追加を確認"));
    }
    run.setObjectName("primary");
    SetRole(run, desktop::ButtonRole::Primary);
    bar->addWidget(&library);
    bar->addWidget(&tags, 1);
    bar->addWidget(&download);
    bar->addWidget(&clean);
    bar->addSpacing(15);
    bar->addWidget(&run);
    bar->addWidget(&close);
    layout->addLayout(bar);

    Sync service(file);
    Json targets, stats, effective;
    std::string lastTarget;
    auto reset = [&]
    {
        clean.hide();
        games.hide();
        stats = nullptr;
        versions.clear();
        versions.setEnabled(false);
        versions.setVisible(importing);
        run.setEnabled(false);
        download.setEnabled(false);
        tags.clear();
        tags.hide();
        download.hide();
        const auto index = target.currentIndex();
        remove.setEnabled(index >= 0);
        const bool standard = index >= 0 && targets.at(index).at("kind") != "git";
        route.setVisible(index >= 0 && !gameId.empty());
        configure.setEnabled(index >= 0);
        queue.setEnabled(index >= 0);
        const bool disabled = index >= 0 && targets.at(index).at("options").at("direction") == "disabled";
        library.setVisible(standard);
        library.setEnabled(standard && !disabled);
        inspect.setEnabled(index >= 0 && !disabled);
        status.setText(index >= 0
                           ? Text(targets.at(index), "url")
                           : Ui("先添加一个独立的私人同步目标。", "Add a dedicated private target first.",
                                "専用の同期先を追加してください。"));
        if (index >= 0)
        {
            const auto& options = targets.at(index).at("options");
            const auto protection = QString(Ui("客户端加密 · %1", "Encryption · %1", "暗号化 · %1"))
                                        .arg(EncryptionText(Text(options, "encrypt")));
            effective = options;
            if (!gameId.empty())
            {
                RouteChange check;
                check.remote = target.currentText().toStdString();
                check.games.push_back(gameId);
                check.preview = true;
                auto result = service.Route(check);
                const auto* plan = std::get_if<Json>(&result);
                if (plan && !plan->at("items").empty())
                {
                    effective = plan->at("items").front().at("effective_before");
                }
                else
                {
                    effective["direction"] = "disabled";
                }
            }
            const auto prefix = SyncRouteLabel(effective) + "    ";
            status.setText(prefix + protection + "    " + status.text());
        }
        modules.setEnabled(false);
        if (!importing && index >= 0)
        {
            const auto remote = targets.at(index).at("id").get<std::string>();
            const auto allowed = Text(effective, "scope");
            if (lastTarget != remote || allowed != "both")
            {
                const auto selected =
                    target.currentText().toStdString() == selectedTarget && !selectedModules.empty()
                        ? QString::fromStdString(selectedModules)
                        : allowed;
                modules.setCurrentIndex(modules.findData(allowed == "both" ? selected : allowed));
                lastTarget = remote;
            }
            const bool enabled = !disabled && effective.at("direction") != "disabled";
            modules.setEnabled(enabled && allowed == "both");
            run.setEnabled(enabled);
        }
        if (disabled)
        {
            details.setPlainText(Ui("目标已停用。可在同步策略中重新选择传输方向。",
                                    "Target disabled. Select a direction in Sync settings to enable it.",
                                    "同期先は無効です。同期設定で方向を選択すると有効になります。"));
            return;
        }
        if (importing)
        {
            details.setPlainText(Ui("添加或选择目标，检查后选择要导入的作品。只导入身份、版本与会话。关联本机"
                                    "程序后再单独取回存档。",
                                    "Inspect a target and select a work. Import identities, editions and "
                                    "sessions only. Link a local program before retrieving saves.",
                                    "同期先を確認し、作品を選んでください。作品、版と履歴を追加します。セーブ"
                                    "はプログラム登録後に取得できます。"));
            return;
        }
        details.setPlainText(
            Ui("可直接预览所选内容。默认按外部 ID 识别作品，存档保持独立。\n"
               "需要手动关联或取回快照时点“检查目标”。只有确定存档兼容时才选择共享版本。\n\n同步会传输标题、"
               "别名、开发商、发行日期、外部 "
               "ID、版本名与程序摘要。"
               "本机路径和快照备注留在本机。游戏本体须另行确认。",
               "Preview directly or inspect to choose a match or snapshot. Saves stay separate "
               "unless you select a compatible edition.\n\nSync includes names, aliases, developers, release "
               "dates, IDs and program digests. Paths and snapshot notes stay local. Game files require "
               "separate approval.",
               "直接プレビューできます。連携先や保存を選ぶには同期先を確認してください。互換性のある版だけを"
               "共有してください"
               "。\n\n"
               "作品名、別名、開発元、発売日、ID、版名、プログラムの要約値を送信します。パスとメモは送信しま"
               "せん。ゲーム本体は別途確認します。"));
    };
    auto reload = [&](const QString& selected = QString())
    {
        const QSignalBlocker block(target);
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
    QObject::connect(&route, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         EditSyncRoutes(dialog, file, std::vector<std::string>(1, gameId),
                                        target.currentText().toStdString());
                         reload(target.currentText());
                     });
    QObject::connect(&queue, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         // 队列会被常驻后台更新。只读取本机记录，避免为了查看离线原因再次连接目标。
                         const auto id = target.currentIndex();
                         if (id < 0)
                         {
                             return;
                         }
                         const auto expected = targets.at(id).at("id");
                         reload(target.currentText());
                         const auto index = target.currentIndex();
                         if (index >= 0 && targets.at(index).at("id") == expected)
                         {
                             details.setPlainText(TransferStatus(targets.at(index)));
                         }
                     });
    QObject::connect(&library, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto& options = targets.at(target.currentIndex()).at("options");
                         SyncLibrary(dialog, file, target.currentText().toStdString(), edition,
                                     options.at("direction") != "upload");
                         reload(target.currentText());
                     });
    QObject::connect(
        &versions, &QComboBox::currentIndexChanged, &dialog,
        [&]
        {
            tags.clear();
            if (versions.currentIndex() < 0 || stats.is_null())
            {
                clean.hide();
                download.setEnabled(false);
                run.setEnabled(false);
                return;
            }
            const auto chosen = versions.currentData().toString();
            if (importing)
            {
                QStringList names;
                for (const auto& [id, release] : stats.at("releases").items())
                {
                    if (Text(release, "game_id") == chosen)
                    {
                        names << Text(release, "name");
                    }
                }
                details.setPlainText(names.join("\n"));
                run.setEnabled(true);
                return;
            }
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
            clean.setVisible(stats.contains("scopes") && stats.at("editions").contains(chosen.toStdString()));
            batches.clear();
            if (stats.contains("games"))
            {
                for (const auto& row : stats.at("games"))
                {
                    if (Text(row, "edition_id") == chosen)
                    {
                        batches.addItem(QString(Ui("批次 %1   ·   %2 个文件", "Batch %1   ·   %2 files",
                                                   "バッチ %1   ·   %2 ファイル"))
                                            .arg(Text(row, "batch").left(12))
                                            .arg(row.at("files").get<int>()),
                                        Text(row, "batch"));
                    }
                }
            }
            batches.setCurrentIndex(batches.count() ? 0 : -1);
            tags.setCurrentIndex(tags.count() ? 0 : -1);
            tags.setVisible(tags.count() > 0);
            download.setVisible(tags.count() > 0);
            pull.setEnabled(receive && batches.count() > 0);
#ifdef _WIN32
            const auto& bindings = targets.at(target.currentIndex()).at("bindings");
            restore.setEnabled(receive && batches.count() > 0 && bindings.contains(edition) &&
                               bindings.at(edition) == chosen.toStdString());
#endif
            push.setEnabled(options.value("direction", "both") != "download");
            const auto mode = effective.value("direction", "both");
            run.setEnabled(mode != "disabled");
            download.setEnabled(mode != "disabled" && mode != "upload" &&
                                effective.value("scope", "both") != "sessions" && tags.count() > 0);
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
    QObject::connect(&configure, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         Configure(dialog, service, targets.at(target.currentIndex()));
                         reload(target.currentText());
                     });
    QObject::connect(&remove, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         if (QMessageBox::question(
                                 &dialog, Ui("解除本机关联", "Unlink target", "連携解除"),
                                 Ui("解除此目标的全部本机版本关联？远端仓库和本机快照都会保留。",
                                    "Unlink all local editions from this target? Remote data and local "
                                    "snapshots will be kept.",
                                    "この同期先の連携をすべて解除しますか？双方のデータは保持されます。"),
                                 QMessageBox::Yes | QMessageBox::Cancel,
                                 QMessageBox::Cancel) == QMessageBox::Yes)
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
                Ui("正在核对远端引用和快照…", "Checking refs and snapshots…", "確認中…"),
                [=, name = target.currentText().toStdString()]
                {
                    return service.Inspect(name);
                },
                [&](const Json& data)
                {
                    stats = data;
                    versions.show();
                    const auto& remote = targets.at(target.currentIndex());
                    if (importing)
                    {
                        const auto& options = remote.at("options");
                        if (options.value("direction", "both") == "upload" ||
                            options.value("scope", "both") == "saves")
                        {
                            status.setText(Ui("该目标未允许下载会话。", "Session downloads are disabled.",
                                              "履歴の受信が無効です。"));
                            return;
                        }
                        versions.setEnabled(true);
                        for (const auto& [id, work] : stats.at("identities").items())
                        {
                            versions.addItem(Text(work, "title") + "  ·  " +
                                                 QString::fromStdString(id.substr(0, 8)),
                                             QString::fromStdString(id));
                        }
                        status.setText(versions.count()
                                           ? Ui("请选择要导入的作品。", "Select a work to import.",
                                                "作品を選択してください。")
                                           : Ui("暂无作品。", "No works found.", "作品がありません。"));
                        return;
                    }
                    const auto& bindings = remote.at("bindings");
                    const auto local = QString::fromStdString(edition);
                    const auto editionLabel = [&](const std::string& id)
                    {
                        if (!stats.at("editions").contains(id))
                        {
                            return QString::fromStdString(id);
                        }
                        const auto game = stats.at("editions").at(id).get<std::string>();
                        return Text(stats.at("identities").at(game), "title") + "  ·  " +
                               Text(stats.at("releases").at(id), "name") + "  ·  " +
                               QString::fromStdString(id.substr(0, 8));
                    };
                    if (bindings.contains(edition) || stats.at("editions").contains(edition))
                    {
                        const auto id = bindings.value(edition, edition);
                        versions.addItem(Ui("已关联    ", "Linked    ", "連携済み    ") + editionLabel(id),
                                         QString::fromStdString(id));
                    }
                    else
                    {
                        versions.setEnabled(true);
                        versions.addItem(Ui("自动识别作品，存档独立",
                                            "Match work automatically, keep saves separate",
                                            "作品を自動照合、セーブは個別"),
                                         local);
                        for (const auto& [id, game] : stats.at("identities").items())
                        {
                            versions.addItem(Ui("仅关联作品    ", "Link work only    ", "作品のみ連携    ") +
                                                 Text(game, "title") + "  ·  " +
                                                 QString::fromStdString(id.substr(0, 8)),
                                             local);
                            versions.setItemData(versions.count() - 1, QString::fromStdString(id),
                                                 Qt::UserRole + 1);
                        }
                        if (!stats.at("identities").empty())
                        {
                            versions.addItem(Ui("新建独立作品", "Create a separate work", "別作品として登録"),
                                             local);
                            versions.setItemData(versions.count() - 1, "new", Qt::UserRole + 1);
                        }
                        for (const auto& [id, game] : stats.at("editions").items())
                        {
                            versions.addItem(
                                Ui("共享兼容存档    ", "Share compatible saves    ", "セーブを共有    ") +
                                    editionLabel(id),
                                QString::fromStdString(id));
                        }
                    }
                    // 来自时间线的快照需要重新检查。远端已变化时不能默认下载另一份快照。
                    if (!selectedSnapshot.empty() && target.currentText().toStdString() == selectedTarget)
                    {
                        const auto index = tags.findData(QString::fromStdString(selectedSnapshot));
                        tags.setCurrentIndex(index);
                        if (index < 0)
                        {
                            download.setEnabled(false);
                            status.setText(Ui("快照已变化，请重新检查。", "Snapshot changed. Check again.",
                                              "保存内容が変わりました。再確認してください。"));
                            return;
                        }
                    }
                    status.setText(QString(Ui("本机版本  %1    ·    每个版本保留 %2 份自动快照",
                                              "Local edition  %1    ·    Keep %2 auto snapshots per edition",
                                              "ローカル版  %1    ·    各版の自動保存を %2 件保持"))
                                       .arg(local)
                                       .arg(remote.at("keep").get<int>()));
                });
        });
    auto start = [&](bool single, bool cleanup = false)
    {
        SyncRequest request;
        request.remote = target.currentText().toStdString();
        request.expectedPolicy = targets.at(target.currentIndex()).at("policy_state").get<std::string>();
        request.installation = installation;
        request.remoteEdition = versions.currentData().toString().toStdString();
        request.remoteGame = versions.currentData(Qt::UserRole + 1).toString().toStdString();
        if (!importing && !single && !cleanup)
        {
            request.expectedTarget = targets.at(target.currentIndex()).at("id");
            request.modules = modules.currentData().toString().toStdString();
            PreviewSync(dialog, status, service, request,
                        [&]
                        {
                            reload(target.currentText());
                        });
            return;
        }
        if (importing)
        {
            request.importWork = true;
            request.remoteGame = versions.currentData().toString().toStdString();
            request.remoteEdition.clear();
        }
        if (single)
        {
            if (tags.currentIndex() < 0)
            {
                return;
            }
            request.expectedTarget = targets.at(target.currentIndex()).at("id");
            request.tag = tags.currentData().toString().toStdString();
        }
        if (cleanup)
        {
            bool accepted = false;
            const auto& remote = targets.at(target.currentIndex());
            request.keep =
                QInputDialog::getInt(&dialog, clean.text(),
                                     Ui("本次为所选版本保留的自动快照数", "Auto snapshots to keep this time",
                                        "今回残す自動保存の数"),
                                     remote.at("keep").get<int>(), 1, 10000, 1, &accepted);
            if (!accepted)
            {
                return;
            }
            request.clean = true;
            request.installation.clear();
            request.remoteGame.clear();
            request.expectedTarget = remote.at("id").get<std::string>();
        }
        request.preview = true;
        execute(
            Ui("正在预览传输…", "Previewing…", "プレビュー中…"),
            [=]
            {
                return service.Run(request);
            },
            [&, request](const Json& preview)
            {
                if (request.clean && preview.at("remove").empty())
                {
                    status.setText(
                        Ui("没有待清理的快照。", "No snapshots to clean up.", "整理対象はありません。"));
                    return;
                }
                const bool restoring = importing && preview.at("identity_match") == "restore";
                const bool accepted =
                    request.clean ? ApproveCleanup(dialog, preview)
                    : importing
                        ? QMessageBox::question(
                              &dialog,
                              restoring ? Ui("恢复入库", "Restore to library", "再登録")
                                        : Ui("导入作品", "Import work", "作品を追加"),
                              QString(Ui("导入 %1 个版本与 %2 条会话？不会下载存档或程序。",
                                         "Import %1 editions and %2 sessions? No saves or programs will be "
                                         "downloaded.",
                                         "%1 版と %2 件の履歴を追加しますか？セーブと本体は取得しません。"))
                                      .arg(preview.at("editions").get<int>())
                                      .arg(preview.at("sessions").get<int>()) +
                                  SyncMetadataNotice(preview),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes
                        : QMessageBox::question(&dialog, Ui("取回快照", "Get snapshot", "取得"),
                                                Ui("将所选快照下载到本机时间线并锁定？",
                                                   "Download and lock the selected snapshot on the timeline?",
                                                   "取得してタイムラインにロックしますか？"),
                                                QMessageBox::Yes | QMessageBox::Cancel,
                                                QMessageBox::Cancel) == QMessageBox::Yes;
                if (!accepted)
                {
                    status.setText(Ui("已取消，没有发布或导入数据。",
                                      "Cancelled. Nothing published or imported.",
                                      "中止しました。データは変更されません。"));
                    return;
                }
                auto apply = request;
                apply.preview = false;
                apply.confirmed = true;
                apply.expectedState = preview.at("sync_state").get<std::string>();
                execute(
                    Ui("正在传输并复核…", "Transferring and verifying…", "転送と確認中…"),
                    [=]
                    {
                        return service.Run(apply);
                    },
                    [&](const Json& result)
                    {
                        reload(target.currentText());
                        if (result.contains("remove"))
                        {
                            status.setText(
                                QString(Ui("已移除 %1 个过期标签，托管端实际回收量未知。",
                                           "Removed %1 expired tags. Remote space reclaimed is unknown.",
                                           "期限切れタグを %1 件削除しました。実際の解放容量は不明です。"))
                                    .arg(result.at("remove").size()));
                            return;
                        }
                        if (importing)
                        {
                            status.setText((result.at("identity_match") == "restore"
                                                ? Ui("已恢复入库    ", "Restored    ", "再登録済み    ")
                                                : Ui("已导入作品    ", "Imported    ", "追加済み    ")) +
                                           Text(result, "title"));
                            return;
                        }
                        const auto& archive = result.at("archive");
                        int conflicts = 0;
                        for (const auto& row : archive.at("snapshots"))
                        {
                            if (row.at("edition_id") == result.at("remote_edition") && row.at("conflict"))
                            {
                                ++conflicts;
                            }
                        }
                        status.setText(conflicts
                                           ? QString(Ui("已保留 %1 份分叉快照，请返回时间线核对。",
                                                        "%1 forked snapshots preserved. Check the timeline.",
                                                        "分岐 %1 件を保存。タイムラインを確認してください。"))
                                                 .arg(conflicts)
                                           : Ui("已完成。请返回时间线查看，游戏目录中的存档保持原样。",
                                                "Done. Check the timeline. Local saves are unchanged.",
                                                "完了しました。手元のセーブは変更されていません。"));
                    });
            });
    };
    auto gameTransfer = [&](bool send)
    {
        SyncRequest request;
        request.remote = target.currentText().toStdString();
        request.expectedPolicy = targets.at(target.currentIndex()).at("policy_state").get<std::string>();
        request.installation = installation;
        request.remoteEdition = versions.currentData().toString().toStdString();
        request.remoteGame = versions.currentData(Qt::UserRole + 1).toString().toStdString();
        request.pushGame = send;
        if (!send)
        {
            request.gameBatch = batches.currentData().toString().toStdString();
            const auto folder = QFileDialog::getSaveFileName(
                &dialog, Ui("指定新建目录的名称", "Name the new folder", "新しいフォルダー名"));
            if (folder.isEmpty())
            {
                return;
            }
            request.output = FilePath(folder);
        }
        request.preview = true;
        execute(
            Ui("正在核对游戏本体…", "Checking game files…", "本体を確認中…"),
            [=]
            {
                return service.Run(request);
            },
            [&, request, send](const Json& plan)
            {
                QMessageBox prompt(
                    QMessageBox::Question, Ui("单独传输游戏本体", "Separate game transfer", "本体の個別転送"),
                    QString(send ? Ui("确认上传所列的 %1 个文件？请展开详情核对私有文件。",
                                      "Upload %1 files? Expand details and review private files.",
                                      "%1 ファイルを送信しますか？詳細を開いて確認してください。")
                                 : Ui("确认将 %1 个文件导出到新目录？程序不会自动启动。",
                                      "Export %1 files to a new folder? No program will be launched.",
                                      "新しいフォルダーに %1 ファイルを書き出しますか？自動起動はしません。"))
                        .arg(plan.at("files").get<int>()),
                    QMessageBox::Yes | QMessageBox::Cancel, &dialog);
                prompt.setDefaultButton(QMessageBox::Cancel);
                if (send)
                {
                    prompt.setInformativeText(
                        QString(Ui("文件共 %1，去重后需上传 %2 内容块数据。",
                                   "Files total %1. New data blocks to upload total %2.",
                                   "ファイル合計 %1、重複排除後の送信データ %2。"))
                            .arg(QLocale().formattedDataSize(plan.at("size").get<qint64>()),
                                 QLocale().formattedDataSize(
                                     plan.at("transfer").at("upload_bytes").get<qint64>())));
                    QStringList names;
                    names << Ui("包含", "Included", "送信対象");
                    for (const auto& path : plan.at("included"))
                    {
                        names << QString::fromStdString(path.get<std::string>());
                    }
                    if (!plan.at("excluded").empty())
                    {
                        names << "" << Ui("排除", "Excluded", "対象外");
                        for (const auto& [path, reason] : plan.at("excluded").items())
                        {
                            const auto why = reason == "save_root" ? Ui("存档", "Save", "セーブ")
                                             : reason == "private" ? Ui("私有文件", "Private", "個人用")
                                                                   : Ui("排除规则", "Pattern", "除外ルール");
                            names << QStringLiteral("[%1] %2").arg(why, QString::fromStdString(path));
                        }
                    }
                    prompt.setDetailedText(names.join("\n"));
                }
                if (prompt.exec() != QMessageBox::Yes)
                {
                    status.setText(Ui("已取消传输。", "Transfer cancelled.", "転送中止。"));
                    return;
                }
                auto apply = request;
                apply.preview = false;
                apply.confirmed = true;
                if (send)
                {
                    apply.expectedState = plan.at("sync_state").get<std::string>();
                }
                execute(
                    Ui("正在传输并复核游戏文件…", "Transferring and verifying game files…",
                       "ゲームファイルを転送・検証中…"),
                    [=]
                    {
                        return service.Run(apply);
                    },
                    [&](const Json& data)
                    {
                        reload(target.currentText());
                        status.setText(QString(Ui("本体传输完成，批次 %1", "Game transfer complete, batch %1",
                                                  "転送完了、バッチ %1"))
                                           .arg(Text(data, "batch").left(12)));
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
#ifdef _WIN32
    QObject::connect(
        &restore, &QPushButton::clicked, &dialog,
        [&]
        {
            if (RestoreInstallation(dialog, file, installation, target.currentText().toStdString(),
                                    batches.currentData().toString().toStdString(),
                                    targets.at(target.currentIndex()).at("policy_state")))
            {
                reload(target.currentText());
                status.setText(Ui("本体恢复完成。", "Game files restored.", "本体を復元しました。"));
            }
        });
#endif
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
    QObject::connect(&clean, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         start(false, true);
                     });
    QObject::connect(&close, &QPushButton::clicked, &dialog, &QDialog::accept);
    reload(QString::fromStdString(selectedTarget));
    if (!selectedSnapshot.empty() && target.currentText().toStdString() == selectedTarget)
    {
        QTimer::singleShot(0, &inspect, &QPushButton::click);
    }
    dialog.exec();
}
