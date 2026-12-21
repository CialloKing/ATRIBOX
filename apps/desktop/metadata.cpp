#include "application/sources.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryFile>
#include <QVBoxLayout>

using namespace atri;

namespace
{
QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

} // namespace

void LibraryWindow::EditMetadata()
{
    if (!Current())
    {
        return;
    }
    const QStringList labels =
        QStringList() << Ui("中文名", "Chinese title", "中国語名") << Ui("原名", "Original title", "原題")
                      << Ui("英文名", "English title", "英語名") << Ui("别名", "Aliases", "別名")
                      << Ui("简介", "Description", "概要") << Ui("厂商", "Developer", "メーカー")
                      << Ui("发售日", "Release date", "発売日") << Ui("发行版本", "Edition", "バージョン")
                      << Ui("封面", "Cover", "表紙") << Ui("背景图", "Background", "背景")
                      << Ui("标签", "Tags", "タグ") << Ui("角色", "Characters", "キャラクター")
                      << Ui("声优", "Cast", "声優") << Ui("相关作品", "Related games", "関連作品")
                      << Ui("评分", "Rating", "評価");
    const auto id = Current()->id;
    auto initial = library_.GetMetadata(id);
    if (const auto* error = std::get_if<Error>(&initial))
    {
        Report(*error);
        return;
    }
    auto info = std::get<Metadata>(std::move(initial));
    QDialog dialog(this);
    dialog.setWindowTitle(Ui("资料与来源 · ", "Metadata · ", "作品情報 · ") + Text(Current()->title));
    dialog.resize(828, 536);
    auto* layout = new QHBoxLayout(&dialog);
    layout->setContentsMargins(22, 22, 22, 22);
    layout->setSpacing(22);
    auto* local = new QVBoxLayout;
    auto* remote = new QVBoxLayout;
    layout->addLayout(local, 4);
    layout->addLayout(remote, 5);
    local->addWidget(new QLabel(Ui("本地资料", "Local data", "ローカル情報")));
    QComboBox field;
    for (const auto& name : MetadataFields())
    {
        field.addItem(labels.at(field.count()), Text(name));
    }
    field.setCurrentIndex(field.findData("description"));
    local->addWidget(&field);
    QLabel origin;
    local->addWidget(&origin);
    QPlainTextEdit editor;
    editor.setPlaceholderText(Ui("填写内容并锁定后，刷新将保留你的修改。",
                                 "Lock a field to keep your edits when refreshing.",
                                 "更新時に変更を保持するには項目をロックします。"));
    local->addWidget(&editor, 2);
    auto* actions = new QHBoxLayout;
    QPushButton save(Ui("保存并锁定", "Save and lock", "保存してロック")),
        unlock(Ui("解除锁定", "Unlock", "ロック解除"));
    actions->addWidget(&save);
    actions->addWidget(&unlock);
    local->addLayout(actions);
    QPlainTextEdit alternatives;
    alternatives.setReadOnly(true);
    alternatives.setPlaceholderText(Ui("关联后可在这里比较各站资料。", "Link a source to compare its data.",
                                       "連携するとデータを比較できます。"));
    local->addWidget(new QLabel(Ui("各来源的内容", "Source values", "取得元別の情報")));
    local->addWidget(&alternatives, 1);
    QPushButton cover(Ui("下载并替换展示封面", "Download and replace cover", "表紙を取得して変更"));
    local->addWidget(&cover);

    auto* top = new QHBoxLayout;
    QComboBox source;
    const auto providers = MetadataSources();
    for (const auto& provider : providers)
    {
        source.addItem(provider.name, provider.key);
    }
    const auto sourceName = [&](const std::string& key)
    {
        if (key == "manual")
        {
            return QString(Ui("手工", "Manual", "手動"));
        }
        if (key == "merged")
        {
            return QString(Ui("合并标签", "Merged tags", "統合タグ"));
        }
        // 旧档案中可能有当前版本已不再提供的来源，保留原标识供核对。
        const auto index = source.findData(Text(key));
        return index < 0 ? Text(key) : source.itemText(index);
    };
    QLineEdit query(Text(Current()->title));
    QPushButton search(Ui("联网搜索", "Search online", "オンライン検索"));
    search.setDefault(true);
    top->addWidget(&source);
    top->addWidget(&query, 1);
    top->addWidget(&search);
    remote->addLayout(top);
    QListWidget matches;
    remote->addWidget(&matches, 1);
    auto* row = new QHBoxLayout;
    QLineEdit external;
    QPushButton fetch(Ui("预览条目", "Preview", "プレビュー"));
    row->addWidget(&external, 1);
    row->addWidget(&fetch);
    remote->addLayout(row);
    QPlainTextEdit preview;
    preview.setPlaceholderText(
        Ui("请选择候选或输入外部 ID，再预览。只会向所选站点发送搜索词或 ID。",
           "Select a result or enter an ID. Only the chosen provider receives your search or ID.",
           "候補を選択するか ID を入力してください。検索語または ID は選択したサイトにのみ送信されます。"));
    preview.setReadOnly(true);
    remote->addWidget(&preview, 2);
    QPushButton bind(Ui("确认关联并更新资料", "Confirm link and update", "連携して更新"));
    bind.setObjectName("primary");
    bind.setEnabled(false);
    remote->addWidget(&bind);
    std::optional<Subject> candidate;
    const auto showField = [&]
    {
        const auto key = field.currentData().toString().toStdString();
        const auto current = info.fields.contains(key) ? info.fields.at(key) : MetadataValue();
        editor.setPlainText(Text(current.value));
        origin.setText(current.locked           ? Ui("手工锁定", "Locked", "ロック中")
                       : current.source.empty() ? Ui("未填写", "Empty", "未入力")
                                                : Ui("当前来源 · ", "Current source · ", "取得元 · ") +
                                                      sourceName(current.source));
        unlock.setEnabled(current.locked);
        alternatives.clear();
        if (info.alternatives.contains(key))
        {
            for (const auto& [from, value] : info.alternatives.at(key))
            {
                alternatives.appendPlainText(sourceName(from) + "\n" + Text(value) + "\n");
            }
        }
        cover.setVisible(key == "cover" && !current.value.empty());
    };
    const auto reset = [&]
    {
        matches.clear();
        preview.clear();
        candidate.reset();
        bind.setEnabled(false);
        const auto key = source.currentData().toString().toStdString();
        external.setPlaceholderText(
            QString(Ui("外部 ID，例如 %1", "External ID, e.g. %1", "外部 ID（例 %1）"))
                .arg(providers.at(source.currentIndex()).example));
        external.setText(info.external_ids.contains(key) ? Text(info.external_ids.at(key)) : QString());
    };
    const auto apply = [&](Result<Metadata> result)
    {
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        info = std::get<Metadata>(std::move(result));
        showField();
    };
    const auto busy = [&](bool wait)
    {
        for (auto* widget : dialog.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        {
            widget->setEnabled(!wait);
        }
        bind.setEnabled(!wait && candidate.has_value());
        unlock.setEnabled(!wait && info.fields.contains(field.currentData().toString().toStdString()) &&
                          info.fields.at(field.currentData().toString().toStdString()).locked);
    };
    connect(&field, &QComboBox::currentIndexChanged, &dialog, showField);
    connect(&source, &QComboBox::currentIndexChanged, &dialog, reset);
    connect(&save, &QPushButton::clicked, &dialog,
            [&]
            {
                apply(library_.EditField(id, field.currentData().toString().toStdString(),
                                         editor.toPlainText().toStdString(), info.revision));
            });
    connect(&unlock, &QPushButton::clicked, &dialog,
            [&]
            {
                apply(library_.EditField(id, field.currentData().toString().toStdString(), std::nullopt,
                                         info.revision));
            });
    connect(&cover, &QPushButton::clicked, &dialog,
            [&]
            {
                busy(true);
                RunAsync(
                    dialog,
                    [url = info.fields.at("cover").value]
                    {
                        return FetchCover(url);
                    },
                    [&](const Result<std::string>& result)
                    {
                        busy(false);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            Report(*error);
                            return;
                        }
                        const auto current = library_.Show(id, info.revision);
                        if (const auto* changed = std::get_if<Error>(&current))
                        {
                            Report(*changed);
                            return;
                        }
                        QTemporaryFile file;
                        const auto& bytes = std::get<std::string>(result);
                        if (!file.open() ||
                            file.write(bytes.data(), bytes.size()) != static_cast<qint64>(bytes.size()) ||
                            !file.flush() || !SaveCover(directory_, Text(id), file.fileName()))
                        {
                            Report(Error(9, "COVER_FAILED",
                                         Ui("封面未保存，请检查图片格式和档案目录",
                                            "Cover not saved. Check image format and profile folder.",
                                            "保存できません。画像形式とフォルダーを確認してください。")));
                            return;
                        }
                        dialog.accept();
                    });
            });
    connect(&search, &QPushButton::clicked, &dialog,
            [&]
            {
                reset();
                busy(true);
                preview.setPlainText(Ui("正在检索…", "Searching…", "検索中…"));
                RunAsync(
                    dialog,
                    [site = source.currentData().toString().toStdString(), term = query.text().toStdString()]
                    {
                        return SearchSubjects(site, term);
                    },
                    [&](const Result<Subjects>& result)
                    {
                        busy(false);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            preview.setPlainText(Text(error->message));
                            return;
                        }
                        for (const auto& item : std::get<Subjects>(result))
                        {
                            auto f = item.fields;
                            auto* hit = new QListWidgetItem(Text(item.external_id + "  ·  " + f["original"] +
                                                                 "  " + f["name_cn"] + "\n" + f["developer"] +
                                                                 "   " + f["released"]),
                                                            &matches);
                            hit->setData(Qt::UserRole, Text(item.external_id));
                        }
                        preview.setPlainText(matches.count()
                                                 ? Ui("选择候选后点击「预览条目」。",
                                                      "Choose a result and click Preview.",
                                                      "候補を選んでプレビューしてください。")
                                                 : Ui("没有匹配的条目", "No matches", "該当なし"));
                    });
            });
    connect(&matches, &QListWidget::currentItemChanged, &dialog,
            [&](QListWidgetItem* item)
            {
                if (item)
                {
                    external.setText(item->data(Qt::UserRole).toString());
                }
            });
    connect(&external, &QLineEdit::textChanged, &dialog,
            [&]
            {
                candidate.reset();
                bind.setEnabled(false);
                preview.clear();
            });
    connect(&fetch, &QPushButton::clicked, &dialog,
            [&]
            {
                candidate.reset();
                busy(true);
                preview.setPlainText(Ui("正在读取…", "Loading…", "読み込み中…"));
                RunAsync(
                    dialog,
                    [site = source.currentData().toString().toStdString(),
                     key = external.text().trimmed().toStdString()]
                    {
                        return FetchSubject(site, key);
                    },
                    [&](const Result<Subject>& result)
                    {
                        busy(false);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            preview.setPlainText(Text(error->message));
                            return;
                        }
                        candidate = std::get<Subject>(result);
                        QStringList lines;
                        for (int i = 0; i < field.count(); ++i)
                        {
                            const auto name = field.itemData(i).toString().toStdString();
                            if (candidate->fields.contains(name))
                            {
                                lines << field.itemText(i) + "\n" + Text(candidate->fields.at(name));
                            }
                        }
                        preview.setPlainText(lines.join("\n\n"));
                        bind.setEnabled(true);
                    });
            });
    connect(&bind, &QPushButton::clicked, &dialog,
            [&]
            {
                if (candidate)
                {
                    apply(library_.ApplySubject(id, *candidate, info.revision, true));
                    reset();
                }
            });
    showField();
    reset();
    dialog.exec();
    Refresh(id);
}
