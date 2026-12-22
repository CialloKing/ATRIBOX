#include "application/sources.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "library_window.hpp"
#include "subject.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <stop_token>
#include <utility>

using namespace atri;

namespace
{
QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

template <typename Work>
auto ForVisibleGame(const Library& library, const Metadata& info, std::stop_token stop, Work work)
{
    // 请求可能要在线程池中排队。到实际发送时再校验，返回时也不把旧资料交给已变化的窗口。
    return [library, id = info.game_id, revision = info.revision, stop,
            work = std::move(work)]() -> decltype(work())
    {
        const auto current = library.Show(id, revision);
        if (const auto* error = std::get_if<Error>(&current))
        {
            return *error;
        }
        if (stop.stop_requested())
        {
            return Error(6, "CANCELLED", "已取消查询");
        }
        auto result = work();
        const auto after = library.Show(id, revision);
        if (const auto* error = std::get_if<Error>(&after))
        {
            return *error;
        }
        return result;
    };
}

QVBoxLayout* RelatedGames(QDialog& dialog, const QString& title, const Games& found, const std::string& id,
                          std::string& openId)
{
    auto* saved = new QVBoxLayout;
    auto* heading = new QLabel(title);
    heading->setTextFormat(Qt::PlainText);
    heading->setWordWrap(true);
    saved->addWidget(heading);
    auto* games = new QListWidget;
    games->setObjectName("relatedGames");
    for (const auto& game : found)
    {
        if (game.id == id)
        {
            continue;
        }
        QStringList editions;
        for (const auto& edition : game.editions)
        {
            editions << Text(edition.name);
        }
        auto* item = new QListWidgetItem(
            Text(game.title) + "\n" + Text(game.id.substr(0, 8)) + "  ·  " + editions.join(" / "), games);
        item->setData(Qt::UserRole, Text(game.id));
        item->setToolTip(item->text().toHtmlEscaped());
    }
    auto* note = new QLabel(
        games->count()
            ? Ui("库内同名或别名匹配，请选择作品", "In your library by title or alias. Choose a game.",
                 "同名または別名で一致した作品を選択")
            : Ui("库内未找到同名作品。可联网预览，不会添加或关联。",
                 "No title match in your library. Online previews will not add or link games.",
                 "該当する登録作品はありません。プレビューで追加や連携は行いません。"));
    note->setObjectName("relatedStatus");
    note->setWordWrap(true);
    saved->addWidget(note);
    if (games->count() == 0)
    {
        delete games;
        saved->addStretch();
        return saved;
    }
    saved->addWidget(games, 1);
    auto* open = new QPushButton(Ui("在库中打开", "Open in library", "ライブラリで開く"));
    open->setObjectName("openRelated");
    saved->addWidget(open);
    const auto select = [&dialog, &openId, games]
    {
        if (const auto* item = games->currentItem())
        {
            openId = item->data(Qt::UserRole).toString().toStdString();
            dialog.accept();
        }
    };
    QObject::connect(open, &QPushButton::clicked, &dialog, select);
    QObject::connect(games, &QListWidget::itemActivated, &dialog, select);
    return saved;
}

bool EditOrder(QWidget& parent, const Library& library, const Metadata& info)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle(Ui("字段来源顺序 · 当前档案", "Source priority · This profile",
                             "情報源の優先順位 · このプロファイル"));
    dialog.resize(780, 510);
    auto* page = new QVBoxLayout(&dialog);
    page->addWidget(
        new QLabel(Ui("按从上到下的顺序取第一个有值的来源。仅预览已保存的资料，不联网或替换展示封面。",
                      "First available source wins. Uses saved data only. Keeps local artwork.",
                      "上から最初に値のある情報源を使用します。通信せず、保存済みの表紙も保持します。")));
    auto* columns = new QHBoxLayout;
    auto* left = new QVBoxLayout;
    columns->addLayout(left, 2);
    page->addLayout(columns, 1);
    QComboBox field;
    auto order = ReadSourceOrder(library.File());
    const auto labels = FieldLabels();
    int index = 0;
    for (const auto& key : MetadataFields())
    {
        if (order.contains(key))
        {
            field.addItem(labels.at(index), Text(key));
        }
        ++index;
    }
    QListWidget sites;
    left->addWidget(&field);
    left->addWidget(&sites, 1);
    auto* controls = new QHBoxLayout;
    QPushButton up(Ui("上移", "Move up", "上へ")), down(Ui("下移", "Move down", "下へ"));
    controls->addWidget(&up);
    controls->addWidget(&down);
    left->addLayout(controls);
    auto* right = new QVBoxLayout;
    columns->addLayout(right, 3);
    right->addWidget(new QLabel(Ui("当前作品 · 合并预览", "Preview for this game", "この作品のプレビュー")));
    QPlainTextEdit preview;
    preview.setReadOnly(true);
    right->addWidget(&preview);
    QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel |
                             QDialogButtonBox::RestoreDefaults);
    buttons.button(QDialogButtonBox::Save)->setText(Ui("保存", "Save", "保存"));
    buttons.button(QDialogButtonBox::Cancel)->setText(Ui("取消", "Cancel", "キャンセル"));
    buttons.button(QDialogButtonBox::RestoreDefaults)
        ->setText(Ui("恢复默认", "Restore defaults", "既定に戻す"));
    page->addWidget(&buttons);
    const auto key = [&]
    {
        return field.currentData().toString().toStdString();
    };
    const auto show = [&](int row)
    {
        sites.clear();
        const auto merged = MergeMetadata(info, order);
        const auto it = merged.fields.find(key());
        for (const auto& source : order.at(key()))
        {
            const auto adopted = it != merged.fields.end() && it->second.source == source;
            sites.addItem((adopted ? "✓  " : "    ") + SourceName(source));
        }
        sites.setCurrentRow(row);
        preview.setPlainText(MetadataPreview(merged));
        if (it != merged.fields.end())
        {
            preview.find(field.currentText() + "  ·  " + SourceName(it->second.source));
        }
    };
    const auto move = [&](int offset)
    {
        const int row = sites.currentRow();
        auto& list = order.at(key());
        std::swap(list.at(row), list.at(row + offset));
        show(row + offset);
    };
    QObject::connect(&sites, &QListWidget::currentRowChanged, &dialog,
                     [&](int row)
                     {
                         up.setEnabled(row > 0);
                         down.setEnabled(row >= 0 && row + 1 < sites.count());
                     });
    QObject::connect(&field, &QComboBox::currentIndexChanged, &dialog,
                     [&]
                     {
                         show(0);
                     });
    QObject::connect(&up, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         move(-1);
                     });
    QObject::connect(&down, &QPushButton::clicked, &dialog,
                     [&]
                     {
                         move(1);
                     });
    QObject::connect(buttons.button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, &dialog,
                     [&]
                     {
                         order = DefaultSourceOrder();
                         show(0);
                     });
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog,
                     [&]
                     {
                         const auto result = SaveSourceOrder(library.File(), order);
                         if (const auto* error = std::get_if<Error>(&result))
                         {
                             QMessageBox::warning(&dialog, brandName, ErrorText(*error));
                             return;
                         }
                         dialog.accept();
                     });
    show(0);
    return dialog.exec() == QDialog::Accepted;
}
} // namespace

void LibraryWindow::EditMetadata()
{
    if (!Current())
    {
        return;
    }
    ShowMetadata(Text(Current()->title), QString(), false);
}

void LibraryWindow::ShowMetadata(const QString& initialQuery, const QString& initialSource, bool related)
{
    if (!Current())
    {
        return;
    }
    const auto labels = FieldLabels();
    const auto id = Current()->id;
    const auto title = Current()->title;
    const auto language = PreferredLanguage(settings_);
    auto initial = library_.GetMetadata(id);
    if (const auto* error = std::get_if<Error>(&initial))
    {
        Report(*error);
        return;
    }
    auto info = std::get<Metadata>(std::move(initial));
    const auto anchor = [&]
    {
        return related ? LocalSubject(Metadata(), initialQuery.toStdString()) : LocalSubject(info, title);
    };
    QDialog dialog(this);
    std::stop_source requests;
    dialog.setWindowTitle(Ui("资料与来源 · ", "Metadata · ", "作品情報 · ") + Text(title));
    dialog.resize(828, 536);
    auto* layout = new QHBoxLayout(&dialog);
    layout->setContentsMargins(22, 22, 22, 22);
    layout->setSpacing(22);
    QWidget localPage;
    auto* local = new QVBoxLayout(&localPage);
    local->setContentsMargins(0, 0, 0, 0);
    auto* remote = new QVBoxLayout;
    layout->addWidget(&localPage, 4);
    localPage.setVisible(!related);
    std::string openId;
    if (related)
    {
        // 关联标题来自当前作品。浏览另一部作品不能复用当前作品的站点 ID 或写入入口。
        dialog.setWindowTitle(Ui("关联作品 · ", "Related game · ", "関連作品 · ") + initialQuery);
        dialog.setProperty("libraryReport", true);
        LibraryView view;
        view.exact_title = true;
        const auto found = library_.List(initialQuery.toStdString(), "", "", "", view);
        if (const auto* error = std::get_if<Error>(&found))
        {
            Report(*error);
            return;
        }
        layout->addLayout(RelatedGames(dialog, initialQuery, std::get<Games>(found), id, openId), 4);
    }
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
    auto* valueRow = new QHBoxLayout;
    QLabel artwork;
    artwork.setObjectName("metadataCover");
    valueRow->addWidget(&artwork);
    valueRow->addWidget(&editor, 1);
    local->addLayout(valueRow, 2);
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
    auto* compare = new QHBoxLayout;
    compare->addWidget(new QLabel(Ui("各来源的内容", "Source values", "取得元別の情報")));
    QComboBox copy;
    copy.setObjectName("metadataCopy");
    copy.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    copy.setPlaceholderText(Ui("复制到编辑框…", "Copy to editor…", "編集欄にコピー…"));
    compare->addWidget(&copy, 1);
    local->addLayout(compare);
    local->addWidget(&alternatives, 1);
    QPushButton cover(Ui("下载并替换展示封面", "Download and replace cover", "表紙を取得して変更"));
    local->addWidget(&cover);
    QPushButton priority(Ui("档案字段来源顺序…", "Profile source priority…", "情報源の優先順位…"));
    priority.setObjectName("sourcePriority");
    local->addWidget(&priority);

    auto* top = new QHBoxLayout;
    QComboBox source;
    source.setObjectName("metadataSource");
    const auto providers = MetadataSources();
    for (const auto& provider : providers)
    {
        source.addItem(SourceName(provider.key), provider.key);
    }
    const auto sourceIndex = source.findData(initialSource);
    if (sourceIndex >= 0)
    {
        source.setCurrentIndex(sourceIndex);
    }
    QLineEdit query(initialQuery);
    query.setObjectName("metadataQuery");
    query.setToolTip(Ui("标题或别名。Bangumi 也支持作品链接或数字 ID。",
                        "Title or alias. Bangumi also accepts a subject link or ID.",
                        "タイトルまたは別名。Bangumi では作品リンクや ID も使えます。"));
    QPushButton search(Ui("联网搜索", "Search online", "オンライン検索"));
    top->addWidget(&source);
    top->addWidget(&query, 1);
    top->addWidget(&search);
    remote->addLayout(top);
    QListWidget matches;
    matches.setObjectName("metadataMatches");
    remote->addWidget(&matches, 1);
    auto* row = new QHBoxLayout;
    QLineEdit external;
    external.setObjectName("metadataId");
    QPushButton fetch(Ui("预览条目", "Preview", "プレビュー"));
    row->addWidget(&external, 1);
    row->addWidget(&fetch);
    remote->addLayout(row);
    QCheckBox single;
    single.setObjectName("refreshOneField");
    remote->addWidget(&single);
    QTabWidget tabs;
    QPlainTextEdit preview, effective;
    preview.setPlaceholderText(
        Ui("请选择候选或输入外部 ID，再预览。只会向所选站点发送搜索词或 ID。",
           "Select a result or enter an ID. Only the chosen provider receives your search or ID.",
           "候補を選択するか ID を入力してください。検索語または ID は選択したサイトにのみ送信されます。"));
    preview.setReadOnly(true);
    effective.setReadOnly(true);
    tabs.addTab(&preview, Ui("来源条目", "Source entry", "取得元の情報"));
    tabs.addTab(&effective, Ui("关联后 · 保留锁定值", "After linking · locks kept", "連携後・ロックを保持"));
    tabs.setTabVisible(1, !related);
    remote->addWidget(&tabs, 2);
    QPushButton bind(Ui("确认关联并更新资料", "Confirm link and update", "連携して更新"));
    bind.setObjectName("primary");
    bind.setEnabled(false);
    remote->addWidget(&bind);
    bind.setVisible(!related);
    for (auto* button : dialog.findChildren<QPushButton*>())
    {
        button->setAutoDefault(false);
    }
    connect(&query, &QLineEdit::returnPressed, &search, &QPushButton::click);
    connect(&external, &QLineEdit::returnPressed, &fetch, &QPushButton::click);
    std::optional<Subject> candidate;
    const auto showField = [&]
    {
        single.setText(
            QString(Ui("仅刷新“%1”", "Refresh only %1", "「%1」のみ更新")).arg(field.currentText()));
        const auto key = field.currentData().toString().toStdString();
        const auto current = info.fields.contains(key) ? info.fields.at(key) : MetadataValue();
        editor.setPlainText(Text(current.value));
        origin.setText(current.locked           ? Ui("手工锁定", "Locked", "ロック中")
                       : current.source.empty() ? Ui("未填写", "Empty", "未入力")
                                                : Ui("当前来源 · ", "Current source · ", "取得元 · ") +
                                                      SourceName(current.source));
        unlock.setEnabled(current.locked);
        alternatives.clear();
        copy.clear();
        if (info.alternatives.contains(key))
        {
            for (const auto& [from, value] : info.alternatives.at(key))
            {
                alternatives.appendPlainText(SourceName(from) + "\n" + SourceValue(key, from, value) + "\n");
                if (key != "rating")
                {
                    copy.addItem(SourceName(from), Text(value));
                }
            }
        }
        copy.setCurrentIndex(-1);
        copy.setVisible(copy.count() > 0);
        if (key == "cover" && artwork.pixmap().isNull())
        {
            // 本地展示封面与来源地址独立。离线时也可检查当前裁剪结果，不显示占位图。
            const auto image = ReadCover(CoverPath(directory_, Text(id)));
            if (!image.isNull())
            {
                const auto crop = CropCover(image, settings_.value("crop/" + Text(id)).toMap());
                artwork.setPixmap(
                    QPixmap::fromImage(crop).scaled(96, 128, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            }
        }
        artwork.setVisible(key == "cover" && !artwork.pixmap().isNull());
        cover.setVisible(key == "cover" && !current.value.empty());
    };
    const auto clearPreview = [&]
    {
        preview.clear();
        effective.clear();
        tabs.setCurrentIndex(0);
        tabs.setTabEnabled(1, false);
        candidate.reset();
        bind.setEnabled(false);
    };
    const auto reset = [&]
    {
        matches.clear();
        clearPreview();
        const auto key = source.currentData().toString().toStdString();
        single.setChecked(false);
        single.setVisible(!related && info.external_ids.contains(key));
        external.setPlaceholderText(
            key == "bangumi" ? Ui("Bangumi 链接或条目 ID", "Bangumi link or ID", "Bangumi リンクまたは ID")
                             : QString(Ui("外部 ID，例如 %1", "External ID, e.g. %1", "外部 ID（例 %1）"))
                                   .arg(providers.at(source.currentIndex()).example));
        external.setText(!related && info.external_ids.contains(key) ? Text(info.external_ids.at(key))
                                                                     : QString());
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
        reset();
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
    connect(&field, &QComboBox::currentIndexChanged, &dialog,
            [&]
            {
                showField();
                if (single.isChecked())
                {
                    clearPreview();
                }
            });
    connect(&single, &QCheckBox::toggled, &dialog,
            [&](bool checked)
            {
                clearPreview();
                bind.setText(checked ? Ui("确认刷新所选字段", "Update selected field", "選択項目を更新")
                                     : Ui("确认关联并更新资料", "Confirm link and update", "連携して更新"));
            });
    connect(&copy, &QComboBox::activated, &dialog,
            [&]
            {
                // 只填充草稿，保留玩家确认、继续编辑或放弃的机会。
                editor.setPlainText(copy.currentData().toString());
                copy.setCurrentIndex(-1);
                editor.setFocus();
            });
    connect(&source, &QComboBox::currentIndexChanged, &dialog, reset);
    connect(&query, &QLineEdit::textEdited, &dialog, reset);
    connect(&priority, &QPushButton::clicked, &dialog,
            [&]
            {
                if (EditOrder(dialog, library_, info))
                {
                    apply(library_.GetMetadata(id));
                }
            });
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
                RunAsync(dialog,
                         ForVisibleGame(library_, info, requests.get_token(),
                                        [url = info.fields.at("cover").value]
                                        {
                                            return FetchCover(url);
                                        }),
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
                             if (!SaveCover(directory_, Text(id), DecodeCover(std::get<std::string>(result))))
                             {
                                 Report(
                                     Error(9, "COVER_FAILED",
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
                const auto site = source.currentData().toString().toStdString();
                const auto input = query.text().trimmed().toStdString();
                const auto term = query.isModified() ? input : TitleQuery(site, input);
                RunAsync(dialog,
                         ForVisibleGame(library_, info, requests.get_token(),
                                        [language, site, term]
                                        {
                                            return SearchSubjects(site, term, language);
                                        }),
                         [&](const Result<Subjects>& result)
                         {
                             busy(false);
                             if (const auto* error = std::get_if<Error>(&result))
                             {
                                 preview.setPlainText(ErrorText(*error));
                                 return;
                             }
                             const auto localGame = anchor();
                             const auto& hits = std::get<Subjects>(result);
                             const bool namesakes =
                                 std::ranges::count_if(hits,
                                                       [&](const Subject& item)
                                                       {
                                                           return CompareSubjects(localGame, item).title ==
                                                                  Evidence::Same;
                                                       }) > 1;
                             for (const auto& item : hits)
                             {
                                 auto label =
                                     SourceName(item.source) + "  ·  " + SubjectLabel(item, language);
                                 const auto evidence =
                                     EvidenceText(CompareSubjects(localGame, item), namesakes);
                                 if (!evidence.isEmpty())
                                 {
                                     label += "\n" + evidence;
                                 }
                                 auto* hit = new QListWidgetItem(label, &matches);
                                 hit->setToolTip(label.toHtmlEscaped());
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
    connect(&external, &QLineEdit::textChanged, &dialog, clearPreview);
    connect(&fetch, &QPushButton::clicked, &dialog,
            [&]
            {
                clearPreview();
                busy(true);
                preview.setPlainText(Ui("正在读取…", "Loading…", "読み込み中…"));
                const auto selected =
                    single.isChecked() ? field.currentData().toString().toStdString() : std::string();
                RunAsync(
                    dialog,
                    ForVisibleGame(library_, info, requests.get_token(),
                                   [language, selected, site = source.currentData().toString().toStdString(),
                                    key = external.text().trimmed().toStdString()]
                                   {
                                       return selected.empty()
                                                  ? FetchSubject(site, key, language)
                                                  : FetchSubjectField(site, key, selected, language);
                                   }),
                    [&](const Result<Subject>& result)
                    {
                        busy(false);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            preview.setPlainText(ErrorText(*error));
                            return;
                        }
                        const auto& detail = std::get<Subject>(result);
                        external.setText(Text(detail.external_id));
                        QStringList lines;
                        lines << SourceName(detail.source) + "  ·  " + Text(detail.external_id);
                        const auto evidence = EvidenceText(CompareSubjects(anchor(), detail), false);
                        if (!evidence.isEmpty())
                        {
                            lines << evidence;
                        }
                        for (int i = 0; i < field.count(); ++i)
                        {
                            const auto name = field.itemData(i).toString().toStdString();
                            if (detail.fields.contains(name))
                            {
                                lines << "" << field.itemText(i)
                                      << SourceValue(name, detail.source, detail.fields.at(name));
                            }
                        }
                        if (related)
                        {
                            preview.setPlainText(lines.join("\n"));
                            return;
                        }
                        const auto existing = info.external_ids.find(detail.source);
                        if (existing != info.external_ids.end() && existing->second != detail.external_id)
                        {
                            lines.prepend(QString(Ui("已关联同站条目 %1，不能直接改绑。",
                                                     "Already linked to %1 on this site. Cannot relink.",
                                                     "このサイトの %1 と連携済みです。変更できません。"))
                                              .arg(Text(existing->second)));
                            preview.setPlainText(lines.join("\n"));
                            return;
                        }
                        preview.setPlainText(lines.join("\n"));
                        candidate = detail;
                        const auto merged =
                            MergeMetadata(info, ReadSourceOrder(library_.File()), Subjects(1, detail));
                        effective.setPlainText(MetadataPreview(merged));
                        tabs.setTabEnabled(1, true);
                        bind.setEnabled(true);
                    });
            });
    connect(&bind, &QPushButton::clicked, &dialog,
            [&]
            {
                if (candidate)
                {
                    apply(library_.ApplySubject(id, *candidate, info.revision, true));
                }
            });
    if (!related)
    {
        showField();
    }
    reset();
    dialog.exec();
    requests.request_stop();
    if (!openId.empty() && std::holds_alternative<Game>(library_.Show(openId)))
    {
        collection_.clear();
        ClearFilters();
        Refresh(openId);
        return;
    }
    Refresh(id);
}
