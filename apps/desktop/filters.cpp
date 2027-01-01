#include "components/layouts.hpp"
#include "components/widgets.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "subject.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QUuid>
#include <QVBoxLayout>

using namespace atri;
namespace
{
LibraryFilter Criteria(const QVariantMap& rule)
{
    LibraryFilter result;
    const auto text = [&](const char* key)
    {
        return rule.value(key).toString().trimmed().toStdString();
    };
    result.installed = text("installed");
    result.source = text("source");
    result.released_from = text("from");
    result.released_to = text("to");
    const auto number = [&](const char* key, auto& field)
    {
        const int value = rule.value(key, -1).toInt();
        if (value >= 0)
        {
            field = value;
        }
    };
    number("min", result.rating_min);
    number("max", result.rating_max);
    number("secondsMin", result.seconds_min);
    number("secondsMax", result.seconds_max);
    const auto tags = [&](const QString& key, TagFilter& f)
    {
        f.mode = rule.value(key + "Mode", "all").toString().toStdString();
        for (const auto& tag : rule.value(key).toString().split(';'))
        {
            if (!tag.trimmed().isEmpty())
            {
                f.tags.push_back(tag.trimmed().toStdString());
            }
        }
    };
    tags("personal", result.personal);
    tags("site", result.site);
    return result;
}
} // namespace

void LibraryWindow::UpdateRules()
{
    const QSignalBlocker block(rules_);
    rules_->clear();
    rules_->addItem(Ui("智能分类…", "Smart lists…", "スマート分類…"));
    settings_.beginGroup("smart");
    for (const auto& key : settings_.childKeys())
    {
        const auto rule = settings_.value(key).toMap();
        if (!rule.value("name").toString().isEmpty())
        {
            rules_->addItem(rule.value("name").toString(), key);
        }
    }
    settings_.endGroup();
    rules_->setCurrentIndex(qMax(0, rules_->findData(ruleId_)));
}

void LibraryWindow::LoadRule(const QVariantMap& rule)
{
    pageGame_.clear();
    // 仅保存条件。每次打开都从当前可访问作品重新取成员。
    const QSignalBlocker blockSearch(search_), blockStatus(filter_);
    conditions_ = rule;
    ruleId_ = rule.value("id").toString();
    homeStamp_.clear();
    search_->setText(rule.value("query").toString());
    // 已保存的收藏状态也按三种进度筛选，避免找不到旧选项时意外展示全库。
    auto status = rule.value("status").toString();
    if (status == "wishlist")
    {
        status = "unplayed";
    }
    else if (status == "paused" || status == "dropped")
    {
        status = "playing";
    }
    filter_->setCurrentIndex(qMax(0, filter_->findData(status)));
    collection_.clear();
    developer_ = rule.value("developer").toString().toStdString();
    criteria_ = Criteria(rule);
    Navigate(Page::Library);
    Refresh();
}

void LibraryWindow::EditFilters()
{
    QDialog dialog(this);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("组合筛选与智能分类", "Filters and smart lists", "絞り込みとスマート分類"));
    dialog.resize(780, 510);
    auto* layout = new QVBoxLayout(&dialog);
    auto* columns = desktop::Columns("filterPanes");
    layout->addWidget(columns, 1);
    auto* form = new QFormLayout;
    columns->addWidget(desktop::Pane(form));
    auto* right = new QVBoxLayout;
    columns->addWidget(desktop::Pane(right));
    QLabel count;
    desktop::SetupMessage(count);
    right->addWidget(&count);
    QListWidget preview;
    preview.setObjectName("filterPreview");
    preview.setMinimumWidth(150);
    right->addWidget(&preview);
    QLineEdit query(search_->text()), from, to, personal, site, name;
    desktop::SetupSearch(
        query, Ui("标题、拼音、别名或标签", "Title, pinyin, alias or tag", "タイトル・ピンイン・別名・タグ"));
    QComboBox status, installed, source, developer, personalMode, siteMode;
    developer.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    status.addItem(filter_->itemText(0));
    AddStatuses(status);
    status.setCurrentIndex(filter_->currentIndex());
    installed.setObjectName("installed");
    const auto any = Ui("不限", "Any", "指定なし");
    installed.addItem(any);
    installed.addItem(Ui("已安装", "Installed", "インストール済み"), "yes");
    installed.addItem(Ui("未安装", "Not installed", "未インストール"), "no");
    source.addItem(any);
    for (const auto& provider : MetadataSources())
    {
        source.addItem(SourceName(provider.key), provider.key);
    }
    developer.addItem(any);
    for (int i = 0; i < developers_->count(); ++i)
    {
        const auto title = developers_->item(i)->data(Qt::UserRole).toString();
        developer.addItem(title, title);
    }
    const auto current = QString::fromStdString(developer_);
    if (!current.isEmpty() && developer.findData(current) < 0)
    {
        developer.addItem(current, current);
    }
    developer.setCurrentIndex(qMax(0, developer.findData(current)));
    form->addRow(Ui("全库关键词", "Library query", "全作品検索"), &query);
    form->addRow(Ui("状态", "Status", "状態"), &status);
    form->addRow(Ui("本机安装", "Installation", "インストール"), &installed);
    form->addRow(Ui("关联来源", "Linked site", "連携サイト"), &source);
    form->addRow(Ui("开发商", "Developer", "ブランド"), &developer);
    const auto pair = [&](const char* label, QWidget& first, QWidget& last)
    {
        auto* line = new QHBoxLayout;
        line->addWidget(&first, 1);
        line->addWidget(&last, 1);
        form->addRow(label, line);
    };
    QSpinBox min, max, secondsMin, secondsMax;
    const auto bounds = [&](QSpinBox& box, const char* key, bool rating)
    {
        box.setRange(rating ? 0 : -1, rating ? 10 : 2147483647);
        box.setSpecialValueText(any);
        box.setValue(conditions_.value(key, box.minimum()).toInt());
        box.setObjectName(key);
    };
    bounds(min, "min", true);
    bounds(max, "max", true);
    bounds(secondsMin, "secondsMin", false);
    bounds(secondsMax, "secondsMax", false);
    pair(Ui("个人评分 · 起止", "Rating · min/max", "個人評価・範囲"), min, max);
    pair(Ui("累计秒数 · 起止", "Seconds · min/max", "秒数・範囲"), secondsMin, secondsMax);
    from.setPlaceholderText("YYYY[-MM[-DD]]");
    to.setPlaceholderText(from.placeholderText());
    pair(Ui("发售时间 · 起止", "Release · from/to", "発売日・範囲"), from, to);
    QList<QComboBox*> modes;
    modes << &personalMode << &siteMode;
    for (auto* mode : modes)
    {
        mode->addItem(Ui("全部", "All", "すべて"), "all");
        mode->addItem(Ui("任一", "Any", "いずれか"), "any");
        mode->addItem(Ui("排除", "Exclude", "除外"), "exclude");
    }
    personal.setPlaceholderText(Ui("用 ; 分隔", "Separate with ;", "; で区切る"));
    site.setPlaceholderText(personal.placeholderText());
    pair(Ui("个人标签", "Personal tags", "個人タグ"), personal, personalMode);
    pair(Ui("站点标签", "Site tags", "サイトタグ"), site, siteMode);
    desktop::RememberWidths(*columns, settings_.fileName(), QList<int>() << 450 << 300);
    auto* saveRow = new QHBoxLayout;
    layout->addLayout(saveRow);
    name.setPlaceholderText(Ui("智能分类名称", "Smart list name", "スマート分類名"));
    name.setObjectName("ruleName");
    saveRow->addWidget(&name, 1);
    QPushButton save(Ui("另存为", "Save as", "新規保存")), update(Ui("保存修改", "Update", "更新")),
        remove(Ui("删除规则", "Delete rule", "ルール削除"));
    SetRole(remove, desktop::ButtonRole::Destructive);
    save.setObjectName("saveRule");
    saveRow->addWidget(&save);
    saveRow->addWidget(&update);
    saveRow->addWidget(&remove);
    update.setVisible(!ruleId_.isEmpty());
    remove.setVisible(!ruleId_.isEmpty());
    auto* actions = new QHBoxLayout;
    layout->addLayout(actions);
    QPushButton reset(Ui("清空条件", "Clear filters", "条件クリア")), apply(Ui("应用筛选", "Apply", "適用")),
        cancel(Ui("取消", "Cancel", "キャンセル"));
    SetRole(reset, desktop::ButtonRole::Destructive);
    actions->addWidget(&reset);
    actions->addStretch();
    actions->addWidget(&cancel);
    actions->addWidget(&apply);
    apply.setDefault(true);
    SetRole(apply, desktop::ButtonRole::Primary);
    apply.setObjectName("applyFilters");
    QVariantMap rule;
    QMap<QString, QComboBox*> choices;
    choices.insert("status", &status);
    choices.insert("developer", &developer);
    choices.insert("installed", &installed);
    choices.insert("source", &source);
    choices.insert("personalMode", &personalMode);
    choices.insert("siteMode", &siteMode);
    QMap<QString, QLineEdit*> edits;
    edits.insert("query", &query);
    edits.insert("personal", &personal);
    edits.insert("site", &site);
    edits.insert("from", &from);
    edits.insert("to", &to);
    edits.insert("name", &name);
    const auto numbers = dialog.findChildren<QSpinBox*>();
    bool clearing = false;
    const auto refresh = [&]
    {
        if (clearing)
        {
            return;
        }
        for (const auto& [key, box] : choices.asKeyValueRange())
        {
            rule[key] = box->currentData();
        }
        for (const auto& [key, edit] : edits.asKeyValueRange())
        {
            rule[key] = edit->text().trimmed();
        }
        for (auto* box : numbers)
        {
            rule[box->objectName()] = box->value() == box->minimum() ? -1 : box->value();
        }
        LibraryView view;
        view.group_play_status = true;
        view.developer = developer.currentData().toString().toStdString();
        view.filter = Criteria(rule);
        const auto games = library_.List(query.text().trimmed().toStdString(),
                                         status.currentData().toString().toStdString(), "", "", view);
        preview.clear();
        const auto* rows = std::get_if<Games>(&games);
        const bool named = rows && !name.text().trimmed().isEmpty();
        apply.setEnabled(rows != nullptr);
        save.setEnabled(named);
        update.setEnabled(named);
        if (!rows)
        {
            count.setText(ErrorText(std::get<Error>(games)));
            return;
        }
        count.setText(
            QString(Ui("全库匹配 %1 部作品", "%1 library matches", "全作品のうち %1 件")).arg(rows->size()));
        for (const auto& game : *rows)
        {
            preview.addItem(QString::fromStdString(game.title + " · " + game.id.substr(0, 8)));
        }
    };
    for (const auto& [key, box] : choices.asKeyValueRange())
    {
        if (key != "status" && key != "developer")
        {
            box->setCurrentIndex(qMax(0, box->findData(conditions_.value(key))));
        }
        connect(box, &QComboBox::currentIndexChanged, &dialog, refresh);
    }
    for (const auto& [key, edit] : edits.asKeyValueRange())
    {
        if (key != "query")
        {
            edit->setText(conditions_.value(key).toString());
        }
        connect(edit, &QLineEdit::textChanged, &dialog, refresh);
    }
    for (auto* box : numbers)
    {
        connect(box, &QSpinBox::valueChanged, &dialog, refresh);
    }
    connect(&reset, &QPushButton::clicked, &dialog,
            [&]
            {
                clearing = true;
                for (auto* box : choices)
                {
                    box->setCurrentIndex(0);
                }
                for (auto* edit : edits)
                {
                    if (edit != &name)
                    {
                        edit->clear();
                    }
                }
                for (auto* box : numbers)
                {
                    box->setValue(box->minimum());
                }
                clearing = false;
                refresh();
            });
    const auto store = [&](const QString& id)
    {
        rule["id"] = id;
        settings_.setValue("smart/" + id, rule);
        settings_.sync();
        dialog.accept();
    };
    connect(&save, &QPushButton::clicked, &dialog,
            [&]
            {
                store(QUuid::createUuid().toString(QUuid::WithoutBraces));
            });
    connect(&update, &QPushButton::clicked, &dialog,
            [&]
            {
                store(ruleId_);
            });
    connect(&remove, &QPushButton::clicked, &dialog,
            [&]
            {
                if (QMessageBox::question(&dialog, brandName,
                                          Ui("只删除智能分类规则？", "Delete only this rule?",
                                             "ルールのみ削除しますか？")) == QMessageBox::Yes)
                {
                    settings_.remove("smart/" + ruleId_);
                    settings_.sync();
                    rule.clear();
                    dialog.accept();
                }
            });
    connect(&apply, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(&cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    refresh();
    if (dialog.exec() == QDialog::Accepted)
    {
        LoadRule(rule);
    }
    else
    {
        UpdateRules();
        advanced_->setChecked(Filtered());
    }
}
