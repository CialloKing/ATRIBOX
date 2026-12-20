#include "save_rules.hpp"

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
    return type == "registry" ? "注册表" : type == "file" ? "文件" : "目录";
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
    dialog.setWindowTitle("存档规则");
    dialog.resize(690, 460);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(12);
    QLabel hint("选择要保护的存档位置。保存前可以核对完整路径。");
    layout->addWidget(&hint);
    QListWidget list;
    list.setAlternatingRowColors(true);
    layout->addWidget(&list, 1);
    auto* controls = new QHBoxLayout;
    QPushButton folder("添加目录"), file("添加文件"), registry("注册表项"), exclude("排除项"), remove("移除");
    controls->addWidget(&folder);
    controls->addWidget(&file);
    controls->addWidget(&registry);
    controls->addStretch();
    controls->addWidget(&exclude);
    controls->addWidget(&remove);
    layout->addLayout(controls);
    auto* switches = new QHBoxLayout;
    QCheckBox exit("退出后备份"), change("存档变更时备份"), key("快捷键  Ctrl+Alt+F8");
    switches->addWidget(&exit);
    switches->addWidget(&change);
    switches->addWidget(&key);
    layout->addLayout(switches);
    auto* limits = new QHBoxLayout;
    QSpinBox interval, keep;
    interval.setRange(0, 1440);
    interval.setSpecialValueText("关闭");
    interval.setSuffix(" 分钟");
    keep.setRange(1, 10000);
    keep.setSuffix(" 份");
    limits->addWidget(new QLabel("运行中定时备份"));
    limits->addWidget(&interval);
    limits->addSpacing(20);
    limits->addWidget(new QLabel("保留自动快照"));
    limits->addWidget(&keep);
    limits->addStretch();
    layout->addLayout(limits);
    auto* bottom = new QHBoxLayout;
    QPushButton load("导入 JSON"), output("导出已保存规则"), cancel("取消"), apply("预览并保存");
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
            engines << (engine == "local" ? "常用目录" : engine);
        }
        if (!engines.isEmpty())
        {
            hint.setText("检测到候选位置，请移除不需要的项目。  " + engines.join(" · "));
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
    QObject::connect(&folder, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         add(QFileDialog::getExistingDirectory(&dialog, "选择存档目录", game.path()),
                             "directory");
                     });
    QObject::connect(&file, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         add(QFileDialog::getOpenFileName(&dialog, "选择存档文件", game.path()), "file");
                     });
    QObject::connect(
        &registry, &QPushButton::clicked, &dialog,
        [&]
        {
            add(QInputDialog::getText(&dialog, "当前用户注册表", "请输入 Software/厂商/产品 子树"),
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
                             &dialog, "排除项", "每行一项，可使用 * 和 ?", masks.join("\n"), &ok);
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
    auto validate = [&](const Json& rules, bool preview) -> Json
    {
        auto result = saves.Configure(installation, rules, revision, preview, !preview);
        if (const auto* error = std::get_if<Error>(&result))
        {
            QMessageBox::warning(&dialog, "存档规则", QString::fromStdString(error->message));
            return nullptr;
        }
        return std::get<Json>(std::move(result));
    };
    QObject::connect(&load, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         QFile input(
                             QFileDialog::getOpenFileName(&dialog, "导入规则", QString(), "JSON (*.json)"));
                         if (input.fileName().isEmpty())
                         {
                             return;
                         }
                         if (!input.open(QIODevice::ReadOnly) || input.size() > 1024 * 1024)
                         {
                             QMessageBox::warning(&dialog, "导入规则", "无法读取文件或文件超过 1 MiB");
                             return;
                         }
                         const auto rules = Json::parse(input.readAll().toStdString(), nullptr, false);
                         if (!rules.is_object())
                         {
                             QMessageBox::warning(&dialog, "导入规则", "请选择有效的 JSON 规则文件");
                             return;
                         }
                         const auto preview = validate(rules, true);
                         if (!preview.is_null())
                         {
                             populate(preview.at("rules"));
                             hint.setText("已载入待确认的规则。预览并保存后生效。");
                         }
                     });
    QObject::connect(&output, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         QSaveFile target(QFileDialog::getSaveFileName(&dialog, "导出规则", "save-rules.json",
                                                                       "JSON (*.json)"));
                         if (target.fileName().isEmpty())
                         {
                             return;
                         }
                         const auto bytes = QByteArray::fromStdString(info.at("rules").dump(2));
                         if (!target.open(QIODevice::WriteOnly) || target.write(bytes) != bytes.size() ||
                             !target.commit())
                         {
                             QMessageBox::warning(&dialog, "导出规则", "无法写入规则文件");
                         }
                     });
    QObject::connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    QObject::connect(&apply, &QPushButton::clicked, &dialog,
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
                         const auto preview = validate(rules, true);
                         if (preview.is_null())
                         {
                             return;
                         }
                         QMessageBox confirm(QMessageBox::Question, "确认存档范围",
                                             "允许备份以下位置并在单独确认后恢复吗？",
                                             QMessageBox::Yes | QMessageBox::Cancel, &dialog);
                         confirm.setTextFormat(Qt::PlainText);
                         confirm.setInformativeText(SaveLocations(preview));
                         confirm.setDefaultButton(QMessageBox::Cancel);
                         if (confirm.exec() == QMessageBox::Yes && !validate(rules, false).is_null())
                         {
                             dialog.accept();
                         }
                     });
    return dialog.exec() == QDialog::Accepted;
}
