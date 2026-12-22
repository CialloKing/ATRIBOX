#include "save_rules.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

using namespace atri;
namespace
{
using Json = Saves::Json;

QString Text(const Json& data, const char* key)
{
    return QString::fromStdString(data.at(key).get<std::string>());
}

QString Kind(const Json& root)
{
    const auto type = root.value("kind", "directory");
    return type == "registry" ? Ui("注册表", "Registry", "レジストリ")
           : type == "file"   ? Ui("文件", "File", "ファイル")
                              : Ui("目录", "Folder", "フォルダー");
}
} // namespace

QString SaveLocations(const Saves::Json& preview)
{
    QStringList locations;
    for (const auto& root : preview.at("resolved"))
    {
        locations << Text(root, "id") + "  ·  " + Kind(root) + "  ·  " + Text(root, "location");
    }
    return locations.join("\n");
}

bool EditSaveRules(QWidget& parent, const Saves& saves, const Saves::Json& info, const QString& executable)
{
    const auto installation = info.at("installation_id").get<std::string>();
    const auto revision = info.at("revision").get<std::int64_t>();
    const QDir game = QFileInfo(executable).absoluteDir();
    QDialog dialog(&parent);
    dialog.setWindowTitle(Ui("存档规则", "Save rules", "保存ルール"));
    dialog.resize(690, 460);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    QLabel hint(Ui("选择要保护的存档位置。保存前可以核对完整路径。",
                   "Select locations to protect. Review full paths before saving.",
                   "保護する場所を選び、保存前にパスを確認してください。"));
    layout->addWidget(&hint);
    QListWidget list;
    list.setAlternatingRowColors(true);
    layout->addWidget(&list, 1);
    auto* controls = new QHBoxLayout;
    QPushButton folder(Ui("添加目录", "Add folder", "フォルダー追加")),
        file(Ui("添加文件", "Add file", "ファイル追加")),
        registry(Ui("注册表项", "Registry key", "レジストリキー")),
        exclude(Ui("排除项", "Exclusions", "除外")), remove(Ui("移除", "Remove", "削除"));
    controls->addWidget(&folder);
    controls->addWidget(&file);
    controls->addWidget(&registry);
    controls->addStretch();
    controls->addWidget(&exclude);
    controls->addWidget(&remove);
    layout->addLayout(controls);
    auto* switches = new QHBoxLayout;
    QCheckBox exit(Ui("退出后备份", "Back up on exit", "終了時に保存")),
        change(Ui("存档变更时备份", "Back up on change", "変更時に保存")),
        key(Ui("快捷键  Ctrl+Alt+F8", "Hotkey  Ctrl+Alt+F8", "キー  Ctrl+Alt+F8"));
    switches->addWidget(&exit);
    switches->addWidget(&change);
    switches->addWidget(&key);
    layout->addLayout(switches);
    auto* limits = new QHBoxLayout;
    QSpinBox interval, keep;
    interval.setRange(0, 1440);
    interval.setSpecialValueText(Ui("关闭", "Off", "無効"));
    interval.setSuffix(Ui(" 分钟", " min", " 分"));
    keep.setRange(1, 10000);
    keep.setSuffix(Ui(" 份", " copies", " 件"));
    limits->addWidget(new QLabel(Ui("运行中定时备份", "Backup interval during play", "プレイ中の定期保存")));
    limits->addWidget(&interval);
    limits->addSpacing(20);
    limits->addWidget(new QLabel(Ui("保留自动快照", "Automatic snapshots to keep", "自動保存の保持数")));
    limits->addWidget(&keep);
    limits->addStretch();
    layout->addLayout(limits);
#ifndef Q_OS_WIN
    // 导入的规则可能还要交回 Windows，保留后台选项的值但不承诺本机执行。
    registry.hide();
    exit.setEnabled(false);
    change.setEnabled(false);
    key.setEnabled(false);
    interval.setEnabled(false);
    keep.setEnabled(false);
    layout->addWidget(new QLabel(Ui("本机仅支持手动备份。", "Only manual backups are available here.",
                                    "この環境では手動バックアップのみ使用できます。")));
#endif
    auto* bottom = new QHBoxLayout;
    QPushButton load(Ui("导入 JSON", "Import JSON", "JSON 読み込み")),
        output(Ui("导出已保存规则", "Export saved rules", "保存済みルールを書き出す")),
        cancel(Ui("取消", "Cancel", "キャンセル")),
        apply(Ui("预览并保存", "Preview and save", "確認して保存"));
    output.setEnabled(!info.at("rules").is_null());
    apply.setObjectName("primary");
    bottom->addWidget(&load);
    bottom->addWidget(&output);
    bottom->addStretch();
    bottom->addWidget(&cancel);
    bottom->addWidget(&apply);
    layout->addLayout(bottom);
    Json roots = Json::array();
    auto refresh = [&]
    {
        list.clear();
        for (const auto& root : roots)
        {
            const auto base = Text(root, "base");
            auto label = Kind(root) + "  ·  " + Text(root, "id") + "     ";
            label += base == "absolute" ? "" : "[" + base + "]  ";
            label += Text(root, "path");
            if (root.contains("exclude"))
            {
                for (const auto& mask : root.at("exclude"))
                {
                    label += "   − " + QString::fromStdString(mask.get<std::string>());
                }
            }
            list.addItem(label);
        }
        apply.setEnabled(!roots.empty());
        if (list.count())
        {
            list.setCurrentRow(list.count() - 1);
        }
    };
    auto populate = [&](const Json& rules)
    {
        roots = rules.value("roots", Json::array());
        exit.setChecked(rules.value("auto_exit", true));
        change.setChecked(rules.value("on_change", false));
        key.setChecked(rules.value("hotkey", false));
        interval.setValue(rules.value("interval_minutes", 0));
        keep.setValue(rules.value("keep", 30));
        refresh();
    };
    if (info.at("rules").is_null())
    {
        populate(Json::object());
        QStringList engines;
        for (const auto& item : info.at("candidates"))
        {
            roots.push_back(item.at("root"));
            const auto engine = Text(item, "engine");
            engines << (engine == "local" ? Ui("常用目录", "Common folders", "主なフォルダー") : engine);
        }
        if (!engines.isEmpty())
        {
            hint.setText(Ui("检测到候选位置，请移除不需要的项目。  ",
                            "Review detected locations and remove any unwanted ones.  ",
                            "検出した候補から不要な項目を外してください。  ") +
                         engines.join(" · "));
            refresh();
        }
    }
    else
    {
        populate(info.at("rules"));
    }
    auto add = [&](QString path, const std::string& kind)
    {
        if (path.isEmpty())
        {
            return;
        }
        Json item;
        int i = 0;
        do
        {
            item["id"] = "save" + std::to_string(++i);
        } while (std::ranges::any_of(roots,
                                     [&](const Json& root)
                                     {
                                         return root.at("id") == item.at("id");
                                     }));
        item["kind"] = kind;
        path = QDir::fromNativeSeparators(path);
        if (kind == "registry")
        {
            item["base"] = "hkcu";
        }
        else
        {
            const auto relative = game.relativeFilePath(path);
            const bool local = QDir::isRelativePath(relative) && !relative.startsWith("../");
            item["base"] = local ? "game" : "absolute";
            if (local)
            {
                path = relative;
            }
        }
        item["path"] = path.toStdString();
        roots.push_back(item);
        refresh();
    };
    QObject::connect(
        &folder, &QPushButton::clicked, &dialog,
        [&]
        {
            add(QFileDialog::getExistingDirectory(
                    &dialog, Ui("选择存档目录", "Choose save folder", "フォルダーを選択"), game.path()),
                "directory");
        });
    QObject::connect(
        &file, &QPushButton::clicked, &dialog,
        [&]
        {
            add(QFileDialog::getOpenFileName(
                    &dialog, Ui("选择存档文件", "Choose save file", "ファイルを選択"), game.path()),
                "file");
        });
    QObject::connect(
        &registry, &QPushButton::clicked, &dialog,
        [&]
        {
            add(QInputDialog::getText(
                    &dialog, Ui("当前用户注册表", "Current user registry", "現在のユーザーのレジストリ"),
                    Ui("请输入 Software/厂商/产品 子树", "Enter a Software/Vendor/Product subtree",
                       "Software/メーカー/製品 のサブツリーを入力")),
                "registry");
        });
    QObject::connect(&list, &QListWidget::currentRowChanged, &dialog,
                     [&](int i)
                     {
                         remove.setEnabled(i >= 0);
                         exclude.setEnabled(i >= 0 && roots.at(i).value("kind", "directory") == "directory");
                     });
    remove.setEnabled(list.currentRow() >= 0);
    exclude.setEnabled(list.currentRow() >= 0 &&
                       roots.at(list.currentRow()).value("kind", "directory") == "directory");
    QObject::connect(&remove, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         roots.erase(static_cast<Json::size_type>(list.currentRow()));
                         refresh();
                     });
    QObject::connect(&exclude, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         auto& root = roots.at(list.currentRow());
                         QStringList masks;
                         for (const auto& mask : root.value("exclude", Json::array()))
                         {
                             masks << QString::fromStdString(mask.get<std::string>());
                         }
                         bool ok = false;
                         const auto lines = QInputDialog::getMultiLineText(
                             &dialog, Ui("排除项", "Exclusions", "除外"),
                             Ui("每行一项，可使用 * 和 ?", "One per line. Wildcards * and ? allowed.",
                                "1 行に 1 件。* と ? が使用可能"),
                             masks.join("\n"), &ok);
                         if (ok)
                         {
                             root["exclude"] = Json::array();
                             for (const auto& line : lines.split('\n', Qt::SkipEmptyParts))
                             {
                                 root["exclude"].push_back(line.toStdString());
                             }
                             refresh();
                         }
                     });
    auto validate = [&](const Json& rules, bool preview, bool listFiles = false) -> Json
    {
        auto result = saves.Configure(installation, rules, revision, preview, !preview, listFiles);
        if (const auto* error = std::get_if<Error>(&result))
        {
            QMessageBox::warning(&dialog, Ui("存档规则", "Save rules", "保存ルール"),
                                 QString::fromStdString(error->message));
            return nullptr;
        }
        return std::get<Json>(std::move(result));
    };
    QObject::connect(
        &load, &QPushButton::clicked, &dialog,
        [&]
        {
            QFile input(QFileDialog::getOpenFileName(
                &dialog, Ui("导入规则", "Import rules", "ルールの読み込み"), QString(), "JSON (*.json)"));
            if (input.fileName().isEmpty())
            {
                return;
            }
            if (!input.open(QIODevice::ReadOnly) || input.size() > 1024 * 1024)
            {
                QMessageBox::warning(&dialog, Ui("导入规则", "Import rules", "ルールの読み込み"),
                                     Ui("无法读取文件或文件超过 1 MiB", "Unreadable or over 1 MiB",
                                        "読み込み不可または 1 MiB 超過"));
                return;
            }
            const auto rules = Json::parse(input.readAll().toStdString(), nullptr, false);
            if (!rules.is_object())
            {
                QMessageBox::warning(&dialog, Ui("导入规则", "Import rules", "ルールの読み込み"),
                                     Ui("请选择有效的 JSON 规则文件", "Select a valid JSON rules file",
                                        "有効な JSON を選択してください"));
                return;
            }
            const auto preview = validate(rules, true);
            if (!preview.is_null())
            {
                populate(preview.at("rules"));
                hint.setText(Ui("已载入待确认的规则。预览并保存后生效。",
                                "Rules loaded. Preview and save to apply.",
                                "読み込みました。確認して保存すると適用されます。"));
            }
        });
    QObject::connect(
        &output, &QPushButton::clicked, &dialog,
        [&]
        {
            const auto rules = saves.ExportRules(installation);
            if (const auto* error = std::get_if<Error>(&rules))
            {
                QMessageBox::warning(&dialog, Ui("导出规则", "Export rules", "ルールを書き出す"),
                                     QString::fromStdString(error->message));
                return;
            }
            QSaveFile target(QFileDialog::getSaveFileName(&dialog,
                                                          Ui("导出规则", "Export rules", "ルールを書き出す"),
                                                          "save-rules.json", "JSON (*.json)"));
            if (target.fileName().isEmpty())
            {
                return;
            }
            const auto bytes = QByteArray::fromStdString(std::get<Json>(rules).dump(2));
            if (!target.open(QIODevice::WriteOnly) || target.write(bytes) != bytes.size() || !target.commit())
            {
                QMessageBox::warning(&dialog, Ui("导出规则", "Export rules", "ルールを書き出す"),
                                     Ui("无法写入规则文件", "Cannot write rules", "書き込みできません"));
            }
        });
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(
        &apply, &QPushButton::clicked, &dialog,
        [&]
        {
            Json rules;
            rules["schema_version"] = 1;
            rules["roots"] = roots;
            rules["auto_exit"] = exit.isChecked();
            rules["on_change"] = change.isChecked();
            rules["hotkey"] = key.isChecked();
            rules["interval_minutes"] = interval.value();
            rules["keep"] = keep.value();
            const auto preview = validate(rules, true, true);
            if (preview.is_null())
            {
                return;
            }
            QMessageBox confirm(QMessageBox::Question,
                                Ui("确认存档范围", "Confirm save locations", "対象の確認"),
                                Ui("允许备份以下位置并在单独确认后恢复吗？",
                                   "Allow backups here and restoration after separate confirmation?",
                                   "バックアップと個別確認後の復元を許可しますか？"),
                                QMessageBox::Yes | QMessageBox::Cancel, &dialog);
            confirm.setTextFormat(Qt::PlainText);
            const auto& selection = preview.at("selection");
            confirm.setInformativeText(
                SaveLocations(preview) + "\n" +
                QString(Ui("包含 %1 项，共 %2。展开详情核对排除项。",
                           "%1 items, %2. Expand details to review exclusions.",
                           "%1 件、合計 %2。詳細で除外項目を確認できます。"))
                    .arg(selection.at("count").get<qulonglong>())
                    .arg(QLocale().formattedDataSize(selection.at("size").get<qint64>())));
            QStringList files;
            const auto& expired = preview.at("expire_after_next");
            if (!expired.empty())
            {
                confirm.setInformativeText(
                    confirm.informativeText() + "\n" +
                    QString(
                        Ui("下次新建自动快照时预计淘汰 %1 份。保存规则不会立即清理。",
                           "The next new auto snapshot would expire %1 snapshots. Saving rules keeps them.",
                           "次の自動保存で %1 件が期限切れになります。ルール保存時には削除しません。"))
                        .arg(expired.size()));
                files << Ui("预计淘汰的快照", "Snapshots expected to expire", "期限切れ予定");
                for (const auto& id : expired)
                {
                    files << QString::fromStdString(id.get<std::string>());
                }
                files << "";
            }
            for (const auto& [id, group] : selection.at("roots").items())
            {
                files << QString::fromStdString(id);
                for (const auto& [path, bytes] : group.at("included").items())
                {
                    files << QStringLiteral("  + %1    %2")
                                 .arg(QString::fromStdString(path),
                                      QLocale().formattedDataSize(bytes.get<qint64>()));
                }
                for (const auto& path : group.at("excluded"))
                {
                    files << "  − " + QString::fromStdString(path.get<std::string>());
                }
            }
            confirm.setDetailedText(files.join("\n"));
            confirm.setDefaultButton(QMessageBox::Cancel);
            if (confirm.exec() == QMessageBox::Yes && !validate(rules, false).is_null())
            {
                dialog.accept();
            }
        });
    return dialog.exec() == QDialog::Accepted;
}
