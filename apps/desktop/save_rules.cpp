#include "save_rules.hpp"
#include "async.hpp"
#include "components/widgets.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QInputDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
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

QString RootKey(const Json& root)
{
    auto path = QDir::fromNativeSeparators(Text(root, "path"));
#ifdef Q_OS_WIN
    path = path.toCaseFolded();
#endif
    // 末尾分隔符让 saves 和 saves-old 保持独立。不同根变量的实际位置交给预览校验。
    return Text(root, "base") + "/" + path + "/";
}

} // namespace

bool SaveRootsOverlap(const Json& first, const Json& second)
{
    const auto a = RootKey(first);
    const auto b = RootKey(second);
    return a.startsWith(b) || b.startsWith(a);
}

QString SaveRootLabel(const Json& root)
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
    return label;
}

QString SaveCandidateDetails(const Json& item)
{
    const auto& category = item.at("category");
    const QString label = category == "save"         ? Ui("存档", "Save", "セーブ")
                          : category == "registry"   ? Ui("注册表", "Registry", "レジストリ")
                          : category == "cache"      ? Ui("缓存", "Cache", "キャッシュ")
                          : category == "screenshot" ? Ui("截图", "Screenshot", "スクリーンショット")
                          : category == "settings"   ? Ui("机器设置", "Settings", "環境設定")
                                                     : Ui("用途未知", "Unknown", "用途不明");
    const auto& level = item.at("confidence");
    const auto confidence = level == "confirmed" ? Ui("已确认", "Confirmed", "確認済み")
                            : level == "high"    ? Ui("置信度高", "High confidence", "信頼度 高")
                            : level == "medium"  ? Ui("置信度中", "Medium confidence", "信頼度 中")
                                                 : Ui("置信度低", "Low confidence", "信頼度 低");
    const auto matched = item.value("matched_save_files", qulonglong(0));
    auto reason = Text(item, "engine") + " · " + Text(item, "evidence");
    if (item.contains("changed_files"))
    {
        const auto count = item.at("changed_files").get<qulonglong>();
        if (matched)
        {
            reason = QString(Ui("%2 个变动文件中 %1 个符合存档特征", "%1 of %2 changes look like saves",
                                "変更 %2 件中 %1 件がセーブデータの特徴に一致"))
                         .arg(matched)
                         .arg(count);
        }
        else
        {
            reason = QString(Ui("依据 %1 个变动文件", count == 1 ? "%1 changed file" : "%1 changed files",
                                "変更ファイル %1 件から推定"))
                         .arg(count);
        }
    }
    else if (item.at("source") == "common")
    {
        reason = Ui("常用目录", "Common folder", "一般的なフォルダー");
    }
    else if (item.at("source") == "observation")
    {
        reason = item.at("evidence") == "created" ? Ui("新建", "Created", "新規")
                                                  : Ui("已修改", "Modified", "変更あり");
    }
    if (item.at("source") == "process" || item.at("source") == "directory")
    {
        const auto source =
            item.at("source") == "process"
                ? Ui("游戏写入或改名", "Game write or rename", "ゲームによる書き込み・名前変更")
                : Ui("写入进程未知", "Writer unknown", "書き込み元不明");
        reason = item.contains("changed_files") ? reason + " · " + source : QString(source);
    }
    if (matched && !item.contains("changed_files"))
    {
        reason += QString(Ui(" · 同目录有 %1 个文件符合存档特征", " · Likely saves in folder (%1)",
                             " · 同じフォルダーのセーブ候補 %1 件"))
                      .arg(matched);
    }
    return label + " · " + confidence + " · " + reason;
}

QString SaveLocations(const Saves::Json& preview)
{
    QStringList locations;
    for (const auto& root : preview.at("resolved"))
    {
        locations << Text(root, "id") + "  ·  " + Kind(root) + "  ·  " + Text(root, "location");
    }
    return locations.join("\n");
}

bool EditSaveRules(QWidget& parent, const Saves& saves, const Saves::Json& info, const QString& executable,
                   [[maybe_unused]] const std::function<void()>& launch, const Json& selectedRoots)
{
    const auto installation = info.at("installation_id").get<std::string>();
    auto revision = info.at("revision").get<std::int64_t>();
    const QDir game = QFileInfo(executable).absoluteDir();
    QDialog dialog(&parent);
    dialog.setWindowTitle(Ui("存档规则", "Save rules", "保存ルール"));
    dialog.setProperty("libraryReport", true);
    dialog.resize(780, 550);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    QLabel hint(Ui("选择要保护的存档位置。保存前可以核对完整路径。",
                   "Select locations to protect. Review full paths before saving.",
                   "保護する場所を選び、保存前にパスを確認してください。"));
    desktop::SetupMessage(hint, desktop::TextRole::Caption);
    auto* header = new QHBoxLayout;
    header->addWidget(&hint, 1);
#ifdef Q_OS_WIN
    const bool configured = !info.at("rules").is_null();
    QPushButton monitor(configured ? Ui("重新监控游戏进程", "Monitor game again", "ゲームプロセスを再監視")
                                   : Ui("监控游戏进程", "Monitor game", "ゲームプロセスを監視"));
    monitor.setObjectName("monitorSaves");
    monitor.setAutoDefault(false);
    header->addWidget(&monitor);
    if (configured)
    {
        hint.setText(Ui("位置选错了？选中下方要更换的位置，重新监控后勾选“替换原位置”。",
                        "To correct a location, select it below, monitor again and check Replace location.",
                        "変更する場所を下で選び、再監視後に「元の場所を置き換える」を選択してください。"));
    }
#endif
    layout->addLayout(header);
    QListWidget list;
    list.setObjectName("saveRoots");
    list.setAlternatingRowColors(true);
    layout->addWidget(&list, 1);
    auto* controls = new QHBoxLayout;
    QPushButton folder(Ui("添加目录", "Add folder", "フォルダー追加")),
        file(Ui("添加文件", "Add file", "ファイル追加")),
        registry(Ui("注册表项", "Registry key", "レジストリキー")),
        exclude(Ui("排除项", "Exclusions", "除外")), remove(Ui("移除", "Remove", "削除"));
    SetRole(remove, desktop::ButtonRole::Destructive);
    controls->addWidget(&folder);
    controls->addWidget(&file);
    controls->addWidget(&registry);
    controls->addStretch();
    controls->addWidget(&exclude);
    controls->addWidget(&remove);
    layout->addLayout(controls);
    auto* suggestions = new QHBoxLayout;
    QComboBox candidates;
    candidates.setObjectName("saveCandidates");
    candidates.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    candidates.setPlaceholderText(
        Ui("查看候选位置与置信度", "Review candidates and confidence", "候補と信頼度を確認"));
    QPushButton select(Ui("添加所选候选", "Add selected", "選択した候補を追加"));
    select.setObjectName("selectCandidate");
    const auto start = Ui("运行前采样", "Sample before play", "起動前に記録");
    QPushButton observe(start);
    observe.setObjectName("observeSaves");
    suggestions->addWidget(&candidates, 1);
    suggestions->addWidget(&select);
    suggestions->addWidget(&observe);
    layout->addLayout(suggestions);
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
    limits->addWidget(desktop::Label(
        Ui("运行中定时备份", "Backup interval during play", "プレイ中の定期保存"), desktop::TextRole::Body));
    limits->addWidget(&interval);
    limits->addSpacing(20);
    limits->addWidget(desktop::Label(Ui("保留自动快照", "Automatic snapshots to keep", "自動保存の保持数"),
                                     desktop::TextRole::Body));
    limits->addWidget(&keep);
    limits->addStretch();
    QPushButton compatibility;
    compatibility.setObjectName("compatibleEditions");
    QMenu versions;
    const auto updateVersions = [&]
    {
        int count = 0;
        for (const auto* action : versions.actions())
        {
            count += action->isChecked() ? 1 : 0;
        }
        compatibility.setText(
            QString(Ui("读取兼容版本 (%1)", "Read other editions (%1)", "互換版を読む (%1)")).arg(count));
    };
    for (const auto& item : info.at("other_editions"))
    {
        auto* version = versions.addAction(Text(item, "name").replace("&", "&&"));
        version->setData(Text(item, "id"));
        version->setCheckable(true);
        const auto& saved = info.at("rules");
        version->setChecked(saved.contains("compatible_editions") &&
                            std::ranges::find(saved.at("compatible_editions"), item.at("id")) !=
                                saved.at("compatible_editions").end());
        QObject::connect(version, &QAction::toggled, &dialog, updateVersions);
    }
    updateVersions();
    compatibility.setMenu(&versions);
    limits->addWidget(&compatibility);
    compatibility.setHidden(versions.isEmpty());
    layout->addLayout(limits);
#ifndef Q_OS_WIN
    // 导入的规则可能还要交回 Windows，保留后台选项的值但不承诺本机执行。
    registry.hide();
    exit.setEnabled(false);
    change.setEnabled(false);
    key.setEnabled(false);
    interval.setEnabled(false);
    keep.setEnabled(false);
    layout->addWidget(desktop::Caption(Ui("本机仅支持手动备份。", "Only manual backups are available here.",
                                          "この環境では手動バックアップのみ使用できます。")));
#endif
    auto* bottom = new QHBoxLayout;
    QPushButton load(Ui("导入 JSON", "Import JSON", "JSON 読み込み")),
        output(Ui("导出已保存规则", "Export saved rules", "保存済みルールを書き出す")),
        cancel(Ui("取消", "Cancel", "キャンセル")),
        apply(Ui("预览并保存", "Preview and save", "確認して保存"));
    output.setEnabled(!info.at("rules").is_null());
    apply.setObjectName("primary");
    SetRole(apply, desktop::ButtonRole::Primary);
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
            list.addItem(SaveRootLabel(root));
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
    populate(info.at("rules").is_null() ? Json::object() : info.at("rules"));
    // 只将已确认规则填入待保存列表。检测结果和文件变化都必须由玩家逐项加入。
    Json choices = Json::array();
    auto showChoices = [&](const Json& directories, const Json& changes)
    {
        candidates.clear();
        choices.clear();
        QSet<QString> seen;
        for (const auto* group : {&directories, &info.at("candidates"), &changes})
        {
            for (const auto& item : *group)
            {
                const auto key = RootKey(item.at("root"));
                if (item.at("source") != "confirmed" && !seen.contains(key))
                {
                    seen.insert(key);
                    const auto& root = item.at("root");
                    const auto prefix = item.at("category") == "registry" ? QString() : Kind(root) + " · ";
                    candidates.addItem(prefix + SaveCandidateDetails(item) + "    " + Text(root, "path"));
                    const auto index = candidates.count() - 1;
                    const auto tip = candidates.itemText(index) + "\n" + Text(item, "location");
                    candidates.setItemData(index, tip.toHtmlEscaped(), Qt::ToolTipRole);
                    choices.push_back(item.at("root"));
                }
            }
        }
        candidates.setCurrentIndex(-1);
        candidates.setEnabled(!choices.empty());
        select.setEnabled(false);
    };
    showChoices(Json::array(), Json::array());
    QObject::connect(&candidates, &QComboBox::currentIndexChanged, &dialog,
                     [&](int index)
                     {
                         select.setEnabled(index >= 0);
                         candidates.setToolTip(candidates.currentData(Qt::ToolTipRole).toString());
                     });
    const auto addChoices = [&](const Json& selected, int replaceRow = -1)
    {
        if (selected.empty())
        {
            return;
        }
        bool overlap = false;
        bool addedFolder = false;
        auto next = roots;
        if (replaceRow >= 0)
        {
            // 替换要么完整应用到草稿，要么保留原样，不能因新位置重叠而只删掉原位置。
            next.erase(static_cast<Json::size_type>(replaceRow));
        }
        for (const auto& choice : selected)
        {
            if (std::ranges::any_of(next,
                                    [&](const Json& root)
                                    {
                                        return SaveRootsOverlap(root, choice);
                                    }))
            {
                overlap = true;
                continue;
            }
            // 再次选中同一位置时保留根 ID 和排除项。
            const bool unchanged = replaceRow >= 0 && RootKey(roots.at(replaceRow)) == RootKey(choice);
            next.push_back(unchanged ? roots.at(replaceRow) : choice);
            addedFolder |= choice.value("kind", "directory") == "directory";
        }
        if (replaceRow >= 0 && overlap)
        {
            hint.setText(
                Ui("新位置与其他规则重叠，未替换。请先移除重叠的规则。",
                   "No replacement made. Remove other overlapping rules first.",
                   "ほかのルールと重なるため置き換えませんでした。重複するルールを外してください。"));
            return;
        }
        roots = std::move(next);
        refresh();
        if (overlap)
        {
            hint.setText(
                Ui("已跳过重叠位置。如需更换范围，请先移除重叠的规则。",
                   "Overlapping locations skipped. Remove overlapping rules to change the scope.",
                   "重複する場所を除外しました。範囲を変更するには、重複するルールを外してください。"));
        }
        else if (addedFolder)
        {
            hint.setText(
                Ui("目录包含子目录和以后新增的文件。可设置排除项，再预览并保存。",
                   "Folders include subfolders and future files. Review exclusions, then preview and save.",
                   "サブフォルダーと今後のファイルも含みます。除外項目を設定し、確認して保存してください。"));
        }
        else
        {
            hint.setText(Ui("请核对所选位置，预览并保存后生效。",
                            "Review the locations, then preview and save.",
                            "場所を確認し、プレビューして保存してください。"));
        }
    };
    addChoices(selectedRoots);
    QObject::connect(&select, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         addChoices(Json::array({choices.at(candidates.currentIndex())}));
                         candidates.setCurrentIndex(-1);
                     });
#ifdef Q_OS_WIN
    QObject::connect(&monitor, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         const auto row = list.currentRow();
                         const auto* target = row >= 0 ? &roots.at(row) : nullptr;
                         const auto selection =
                             MonitorSaveFiles(dialog, saves, installation, revision, launch, target);
                         addChoices(selection.roots, selection.replace ? row : -1);
                     });
#endif
    Json baseline;
    QObject::connect(
        &observe, &QPushButton::clicked, &dialog,
        [&]
        {
            if (baseline.is_null())
            {
                QMessageBox prompt(QMessageBox::Question, start,
                                   Ui("比较游戏目录及下两层子目录的文件大小与修改时间？最多检查 4096 "
                                      "项。不会启动游戏或读取文件内容。",
                                      "Compare sizes and modification times up to two folders deep? Checks "
                                      "up to 4096 items without starting the game or reading file contents.",
                                      "ゲームフォルダーと下位 2 階層のサイズと更新日時を比較しますか？最大 "
                                      "4096 件。ゲーム起動や内容の読み込みは行いません。"),
                                   QMessageBox::Yes | QMessageBox::Cancel, &dialog);
                prompt.setTextFormat(Qt::PlainText);
                prompt.setInformativeText(game.absolutePath());
                prompt.setDefaultButton(QMessageBox::Cancel);
                if (prompt.exec() != QMessageBox::Yes)
                {
                    return;
                }
            }
            observe.setEnabled(false);
#ifdef Q_OS_WIN
            monitor.setEnabled(false);
#endif
            hint.setText(Ui("正在采样…", "Sampling…", "記録中…"));
            RunAsync(
                observe,
                [saves, installation, baseline]
                {
                    return saves.Observe(installation, baseline);
                },
                [&](const Result<Json>& result)
                {
                    observe.setEnabled(true);
#ifdef Q_OS_WIN
                    monitor.setEnabled(true);
#endif
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        hint.setText(ErrorText(*error));
                        baseline = nullptr;
                        observe.setText(start);
                        return;
                    }
                    const auto& sample = std::get<Json>(result);
                    if (baseline.is_null())
                    {
                        if (sample.at("revision") != revision)
                        {
                            hint.setText(Ui("作品已变化，请重新打开存档规则。",
                                            "The game changed. Reopen save rules.",
                                            "作品が変更されました。保存ルールを開き直してください。"));
                            return;
                        }
                        baseline = sample.at("observation");
                        observe.setText(Ui("比较变化", "Compare changes", "変化を比較"));
                        hint.setText(
                            Ui("请手工运行游戏、存档并退出，再点击“比较变化”。",
                               "Run the game, save and exit, then choose Compare changes.",
                               "ゲームを起動し、セーブして終了後に「変化を比較」を押してください。"));
                        return;
                    }
                    revision = sample.at("revision");
                    const auto& changes = sample.at("candidates");
                    showChoices(sample.at("directories"), changes);
                    baseline = nullptr;
                    observe.setText(start);
                    hint.setText(
                        QString(
                            Ui("发现 %1 个变动文件。请从候选中选择存档目录或单个文件。",
                               "%1 files changed. Select a save folder or an individual file.",
                               "変更ファイルは %1 件。保存フォルダーまたは個別ファイルを選択してください。"))
                            .arg(changes.size()));
                });
        });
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
        addChoices(Json::array({item}));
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
            QMessageBox::warning(&dialog, Ui("存档规则", "Save rules", "保存ルール"), ErrorText(*error));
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
            auto rules = Json::parse(input.readAll().toStdString(), nullptr, false);
            if (!rules.is_object())
            {
                QMessageBox::warning(&dialog, Ui("导入规则", "Import rules", "ルールの読み込み"),
                                     Ui("请选择有效的 JSON 规则文件", "Select a valid JSON rules file",
                                        "有効な JSON を選択してください"));
                return;
            }
            // 可交换文件只提供选择器。共享权限始终使用玩家在本机菜单中的显式选择。
            rules.erase("compatible_editions");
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
                                     ErrorText(*error));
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
            QStringList shared;
            for (const auto* action : versions.actions())
            {
                if (action->isChecked())
                {
                    const auto id = action->data().toString();
                    rules["compatible_editions"].push_back(id.toStdString());
                    shared << action->text().replace("&&", "&") + "  ·  " + id;
                }
            }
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
            if (!shared.empty())
            {
                confirm.setInformativeText(
                    confirm.informativeText() + "\n\n" +
                    Ui("允许此安装实例读取以下版本中根 ID 和类型相同的快照。恢复前仍需确认。\n",
                       "Allow this installation to read snapshots with matching root IDs and types. Restores "
                       "require confirmation.\n",
                       "次の互換版でルート ID "
                       "と種類が一致するスナップショットを読み込みます。復元は別途確認します。\n") +
                    shared.join("\n"));
            }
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
