#include "batch_metadata.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "components/widgets.hpp"
#include "subject.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QHeaderView>
#include <QLabel>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <deque>
#include <optional>

namespace
{
using namespace atri;

QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

QImage ReadBatchCover(const MetadataValue& image, const ImportSources& sources)
{
    if (image.locked || !BatchSourceAvailable(image.source))
    {
        return QImage();
    }
    const auto bytes = sources.cover(image.value);
    const auto* data = std::get_if<std::string>(&bytes);
    return data ? DecodeCover(*data) : QImage();
}

QString FieldName(const std::string& key)
{
    const auto& fields = MetadataFields();
    return FieldLabels().at(std::ranges::find(fields, key) - fields.begin());
}

struct Choice
{
    std::string site;
    Subjects hits;
    std::optional<std::size_t> exact;
    Subject detail;
    QString error;
    QComboBox* box = nullptr;
};

struct Row
{
    Metadata current;
    Subject anchor;
    QStringList terms;
    int attempt = 0;
    std::vector<Choice> choices;
    Subjects patch;
    bool failed = false;
    bool done = false;
};

class BatchDialog final : public QDialog
{
  public:
    BatchDialog(QWidget* parent, const Library& library, std::vector<BatchItem>& items, bool fill,
                const ImportSources& sources, const std::string& quickSite);

  private:
    void Inspect(int index);
    void InspectPage(int first);
    void Start(bool retry);
    void PrepareTerms(int i);
    bool TryNextTerm(int i);
    void Next();
    void Finish(int index);
    void Preview();
    void Apply();
    void Busy(bool busy);
    void Cancel();
    void ResultText(int i, const QString& text);
    bool Ready(int i) const;
    Library library_;
    std::vector<BatchItem>& items_;
    std::vector<Row> rows_;
    bool fill_;
    bool quick_ = false;
    ImportSources sources_;
    SourceOrder order_;
    std::set<std::string> fields_;
    std::vector<std::string> sites_;
    std::deque<std::pair<int, int>> queue_;
    std::size_t total_ = 0;
    QElapsedTimer elapsed_;
    QTimer clock_;
    QLabel counter_;
    void UpdateCounter()
    {
        counter_.setText(QString("%1 / %2  ·  %3 s")
                             .arg(total_ - queue_.size())
                             .arg(total_)
                             .arg(elapsed_.elapsed() / 1000.0, 0, 'f', 1));
    }
    unsigned generation_ = 0, imageRequest_ = 0;
    bool writing_ = false;
    QMenu menu_;
    QPushButton sitesButton_, start_, retry_, stop_, apply_;
    // 父控件先构造，确保栈上的子控件先于父控件析构。
    QWidget options_;
    QCheckBox missing_;
    QTableWidget table_;
    QLabel progress_, cover_;
    QPlainTextEdit preview_;
};

BatchDialog::BatchDialog(QWidget* parent, const Library& library, std::vector<BatchItem>& items, bool fill,
                         const ImportSources& sources, const std::string& quickSite)
    : QDialog(parent), library_(library), items_(items), rows_(items.size()), fill_(fill), sources_(sources),
      order_(ReadSourceOrder(library.File())), menu_(this)
{
    setProperty("libraryReport", true);
    setWindowTitle(fill ? Ui("批量补全资料", "Fill metadata", "資料の一括補完")
                        : Ui("批量联网匹配", "Match online", "一括検索"));
    resize(1060, 620);
    auto* layout = new QVBoxLayout(this);
    auto* tools = new QHBoxLayout;
    layout->addLayout(tools);
    sitesButton_.setText(Ui("选择站点…", "Choose sites…", "サイトを選択…"));
    sitesButton_.setMenu(&menu_);
    menu_.setObjectName("batchSites");
    for (const auto& site : MetadataSources())
    {
        if (BatchSourceAvailable(site.key))
        {
            auto* action = menu_.addAction(SourceName(site.key));
            action->setData(site.key);
            action->setCheckable(true);
            connect(action, &QAction::toggled, this,
                    [this]
                    {
                        QStringList names;
                        for (auto* a : menu_.actions())
                        {
                            if (a->isChecked())
                            {
                                names << a->text();
                            }
                        }
                        sitesButton_.setToolTip(names.join(", "));
                        sitesButton_.setText(
                            QString(Ui("站点 (%1)", "Sites (%1)", "サイト (%1)")).arg(names.size()));
                        start_.setEnabled(!names.empty());
                    });
            if (!fill_ && quickSite == site.key)
            {
                action->setChecked(true);
                quick_ = true;
            }
        }
    }
    tools->addWidget(&sitesButton_);
    start_.setText(Ui("联网预览", "Preview online", "オンライン確認"));
    start_.setObjectName("batchLookup");
    start_.setEnabled(false);
    start_.setVisible(!quick_);
    tools->addWidget(&start_);
    retry_.setText(Ui("重试失败及已取消项", "Retry failed or cancelled", "失敗・中止分を再試行"));
    retry_.setObjectName("batchRetry");
    tools->addWidget(&retry_);
    stop_.setText(Ui("停止", "Stop", "停止"));
    stop_.setObjectName("batchStop");
    tools->addWidget(&stop_);
    tools->addStretch();
    auto* choices = new QHBoxLayout(&options_);
    choices->setContentsMargins(0, 0, 0, 0);
    for (const auto& key : FillFields())
    {
        auto* box = new QCheckBox(FieldName(key));
        box->setObjectName(Text(key));
        box->setChecked(true);
        choices->addWidget(box);
    }
    missing_.setText(Ui("仅填缺失字段", "Missing only", "未登録のみ"));
    missing_.setChecked(true);
    choices->addWidget(&missing_);
    layout->addWidget(&options_);
    options_.setVisible(fill);
    auto* hint = new QLabel(
        Ui("仅向选中站点发送标题或条目 ID。逐行选择候选或跳过，核对后勾选作品。",
           "Only titles or IDs go to chosen sites. Check each game after reviewing or skipping candidates.",
           "選択サイトへタイトルまたは ID のみ送信。候補を選び作品をチェックしてください。"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    auto* body = new QHBoxLayout;
    layout->addLayout(body, 1);
    table_.setObjectName("batchResults");
    table_.setColumnCount(2);
    table_.setHorizontalHeaderLabels(QStringList()
                                     << Ui("作品", "Game", "作品") << Ui("结果", "Result", "結果"));
    table_.setColumnWidth(0, 210);
    table_.setColumnWidth(1, 180);
    table_.setSelectionBehavior(QAbstractItemView::SelectRows);
    table_.setSelectionMode(QAbstractItemView::SingleSelection);
    table_.setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_.verticalHeader()->setDefaultSectionSize(42);
    table_.setRowCount(static_cast<int>(items.size()));
    for (int i = 0; i < table_.rowCount(); ++i)
    {
        const auto& item = items[i];
        auto* title = new QTableWidgetItem(Text(item.title) +
                                           (fill ? " · " + Text(item.game.substr(0, 8)) : QString()));
        title->setToolTip(item.context.toHtmlEscaped());
        table_.setItem(i, 0, title);
        table_.setItem(i, 1, new QTableWidgetItem);
    }
    body->addWidget(&table_, 3);
    auto* detail = new QVBoxLayout;
    body->addLayout(detail, 2);
    cover_.setAlignment(Qt::AlignCenter);
    cover_.setTextFormat(Qt::PlainText);
    detail->addWidget(&cover_);
    preview_.setReadOnly(true);
    preview_.setObjectName("batchPreview");
    detail->addWidget(&preview_, 1);
    auto* actions = new QHBoxLayout;
    layout->addLayout(actions);
    progress_.setTextFormat(Qt::PlainText);
    progress_.setWordWrap(true);
    actions->addWidget(&progress_, 1);
    actions->addWidget(&counter_);
    connect(&clock_, &QTimer::timeout, this, &BatchDialog::UpdateCounter);
    auto* closeButton = new QPushButton(Ui("关闭", "Close", "閉じる"));
    actions->addWidget(closeButton);
    apply_.setText(fill ? Ui("确认写入勾选项", "Apply checked", "選択分を書き込む")
                        : Ui("采用勾选关联", "Use checked links", "連携を確定"));
    apply_.setObjectName("batchConfirm");
    SetRole(apply_, desktop::ButtonRole::Primary);
    actions->addWidget(&apply_);
    connect(&table_, &QTableWidget::currentCellChanged, this,
            [this]
            {
                Preview();
            });
    connect(&start_, &QPushButton::clicked, this,
            [this]
            {
                Start(false);
            });
    connect(&retry_, &QPushButton::clicked, this,
            [this]
            {
                Start(true);
            });
    connect(&stop_, &QPushButton::clicked, this, &BatchDialog::Cancel);
    connect(&apply_, &QPushButton::clicked, this, &BatchDialog::Apply);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
    Busy(false);
    table_.setCurrentCell(0, 0);
    InspectPage(0);
}

void BatchDialog::InspectPage(int first)
{
    // 全库初检分段进行，让窗口能及时绘制、关闭并处理权限变动。
    const int end = std::min(first + 8, table_.rowCount());
    for (int i = first; i < end; ++i)
    {
        Inspect(i);
        if (table_.currentRow() == i)
        {
            Preview();
        }
    }
    const bool ready = end == table_.rowCount();
    sitesButton_.setEnabled(ready);
    progress_.setText(QString(Ui("本地检查 %1 / %2", "Local check %1 / %2", "ローカル確認 %1 / %2"))
                          .arg(end)
                          .arg(table_.rowCount()));
    if (!ready)
    {
        QTimer::singleShot(0, this,
                           [this, end]
                           {
                               InspectPage(end);
                           });
    }
    else if (quick_)
    {
        Start(false);
    }
}

void BatchDialog::ResultText(int i, const QString& text)
{
    auto* cell = table_.item(i, 1);
    const auto result = quick_ && items_[i].preferSteam ? "Steam · " + text : text;
    cell->setText(result);
    cell->setToolTip(result.toHtmlEscaped());
}

void BatchDialog::Inspect(int i)
{
    auto& row = rows_[i];
    row = Row();
    items_[i].cover = QImage();
    auto* title = table_.item(i, 0);
    title->setCheckState(Qt::Unchecked);
    title->setFlags(title->flags() & ~Qt::ItemIsUserCheckable);
    auto& item = items_[i];
    title->setText(Text(item.title));
    if (fill_)
    {
        const auto info = library_.GetMetadata(item.game);
        if (const auto* error = std::get_if<Error>(&info))
        {
            ResultText(i, ErrorText(*error));
            row.failed = true;
            return;
        }
        row.current = std::get<Metadata>(info);
        const auto game = library_.Show(item.game, row.current.revision);
        if (const auto* error = std::get_if<Error>(&game))
        {
            ResultText(i, ErrorText(*error));
            row.failed = true;
            return;
        }
        item.title = std::get<Game>(game).title;
        title->setText(Text(item.title + " · " + item.game.substr(0, 8)));
    }
    row.anchor = LocalSubject(row.current, item.title);
    if (fill_ || item.program.empty())
    {
        row.terms << Text(item.title);
    }
    if (!item.edition.empty())
    {
        row.anchor.fields["edition"] = item.edition;
    }
    QStringList missing;
    for (const auto& key : FillFields())
    {
        if (!row.current.fields.contains(key))
        {
            missing << FieldName(key);
        }
    }
    ResultText(i, fill_ ? (missing.empty()
                               ? Ui("资料完整", "Complete", "登録済み")
                               : QString(Ui("缺少 %1", "Missing %1", "不足 %1")).arg(missing.join(" / ")))
                        : Ui("待匹配", "Pending", "検索待ち"));
}

bool BatchDialog::Ready(int i) const
{
    const auto& row = rows_[i];
    return !row.done && !row.failed && !row.patch.empty();
}

void BatchDialog::Busy(bool busy)
{
    if (busy)
    {
        elapsed_.start();
        clock_.start(150);
        UpdateCounter();
    }
    else
    {
        clock_.stop();
    }
    const bool started = !sites_.empty();
    stop_.setEnabled(busy);
    table_.setEnabled(!writing_);
    retry_.setEnabled(!busy && started && std::ranges::any_of(rows_, &Row::failed));
    apply_.setEnabled(!busy && started);
    if (started)
    {
        start_.setEnabled(false);
    }
    sitesButton_.setEnabled(!started);
    options_.setEnabled(!started);
    for (const auto& row : rows_)
    {
        for (const auto& choice : row.choices)
        {
            choice.box->setEnabled(!busy && !row.done);
        }
    }
}

void BatchDialog::Start(bool retry)
{
    if (!retry)
    {
        for (auto* box : options_.findChildren<QCheckBox*>())
        {
            if (box != &missing_ && box->isChecked())
            {
                fields_.insert(box->objectName().toStdString());
            }
        }
        if (fill_ && fields_.empty())
        {
            progress_.setText(Ui("请选择补全字段", "Select fields", "項目を選択"));
            return;
        }
        for (auto* site : menu_.actions())
        {
            if (site->isChecked())
            {
                sites_.push_back(site->data().toString().toStdString());
                const auto col = table_.columnCount();
                table_.insertColumn(col);
                const bool mixed = quick_ && std::ranges::any_of(items_, &BatchItem::preferSteam);
                const auto name = mixed ? site->text() + " / Steam" : site->text();
                table_.setHorizontalHeaderItem(col, new QTableWidgetItem(name));
                if (mixed)
                {
                    sitesButton_.setToolTip(name);
                }
                table_.setColumnWidth(col, 210);
            }
        }
    }
    for (int i = 0; i < table_.rowCount(); ++i)
    {
        auto& row = rows_[i];
        if (row.done || (retry && !row.failed))
        {
            continue;
        }
        for (int j = 2; j < table_.columnCount(); ++j)
        {
            table_.removeCellWidget(i, j);
        }
        if (retry)
        {
            Inspect(i);
        }
        if (row.failed)
        {
            continue;
        }
        if (fill_ && missing_.isChecked() &&
            std::ranges::all_of(fields_,
                                [&](const auto& key)
                                {
                                    return row.current.fields.contains(key);
                                }))
        {
            ResultText(i, Ui("已跳过 · 无缺项", "Skipped · complete", "スキップ・登録済み"));
            continue;
        }
        ResultText(i, Ui("排队中", "Queued", "待機中"));
        row.choices.resize(sites_.size());
        for (int j = 0; j < static_cast<int>(sites_.size()); ++j)
        {
            auto* box = new QComboBox;
            box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            box->addItem(Ui("跳过此站", "Skip site", "除外"));
            box->setCurrentIndex(-1);
            table_.setCellWidget(i, j + 2, box);
            row.choices[j].box = box;
            row.choices[j].site = quick_ && items_[i].preferSteam ? "steam" : sites_[j];
            connect(box, &QComboBox::activated, this,
                    [this, i, j, box](int index)
                    {
                        if (rows_[i].done || rows_[i].choices[j].box != box)
                        {
                            return;
                        }
                        table_.setCurrentCell(i, 0);
                        auto& choice = rows_[i].choices[j];
                        choice.error.clear();
                        choice.detail = Subject();
                        if (index > 0)
                        {
                            queue_.emplace_back(i, j);
                            total_ = 1;
                            Busy(true);
                            Next();
                        }
                        else
                        {
                            Finish(i);
                            Busy(false);
                            Preview();
                        }
                    });
            queue_.emplace_back(i, j);
        }
    }
    total_ = queue_.size();
    Busy(true);
    Next();
}

void BatchDialog::PrepareTerms(int i)
{
    const auto& item = items_[i];
    RunAsync(
        *this,
        [program = item.program, root = item.scanRoot, steamTitle = item.steam ? item.title : std::string()]
        {
            return ImportSearchTerms(SuggestScanTitles(program, steamTitle, root)).mid(0, maxSearchTitles);
        },
        [this, i, token = generation_](const QStringList& terms)
        {
            if (token != generation_)
            {
                return;
            }
            auto& row = rows_[i];
            row.terms = terms;
            if (terms.empty())
            {
                // 只识别到通用启动器名称时留给用户改标题，避免向站点发送无意义的检索词。
                row.failed = true;
                ResultText(i, Ui("请在扫描清单中填写标题", "Enter a title in the scan list",
                                 "スキャン一覧でタイトルを入力してください"));
                while (!queue_.empty() && queue_.front().first == i)
                {
                    queue_.pop_front();
                }
            }
            Next();
        });
}

bool BatchDialog::TryNextTerm(int i)
{
    auto& row = rows_[i];
    // 每轮共用一个名称。任何站点命中或报错都保留本轮结果，不能混入其他名称的候选。
    if (row.attempt + 1 >= row.terms.size() || std::ranges::any_of(row.choices,
                                                                   [](const Choice& choice)
                                                                   {
                                                                       return !choice.error.isEmpty() ||
                                                                              !choice.hits.empty();
                                                                   }))
    {
        return false;
    }
    ++row.attempt;
    for (int j = static_cast<int>(sites_.size()) - 1; j >= 0; --j)
    {
        queue_.emplace_front(i, j);
    }
    total_ += sites_.size();
    return true;
}

void BatchDialog::Next()
{
    if (queue_.empty())
    {
        UpdateCounter();
        const auto failed = std::ranges::count_if(rows_, &Row::failed);
        const auto completed = std::ranges::count_if(rows_, &Row::done);
        const auto pending = std::ranges::count_if(rows_,
                                                   [](const Row& row)
                                                   {
                                                       return !row.done && !row.failed && !row.patch.empty();
                                                   });
        progress_.setText(
            QString(Ui("待确认 %1 · 已写入 %2 · 失败或已取消 %3",
                       "Pending %1 · saved %2 · failed/cancelled %3", "要確認 %1・保存 %2・失敗/中止 %3"))
                .arg(pending)
                .arg(completed)
                .arg(failed));
        // 请求完成的行已刷新过预览，任务收尾时不再重复下载封面。
        if (writing_ || !total_)
        {
            Preview();
        }
        writing_ = false;
        Busy(false);
        return;
    }
    const auto [i, j] = queue_.front();
    auto& row = rows_[i];
    progress_.setText(Text(items_[i].title));
    if (writing_)
    {
        queue_.pop_front();
        const auto result = library_.ApplySubjects(items_[i].game, row.patch, row.current.revision, true);
        if (const auto* error = std::get_if<Error>(&result))
        {
            row.failed = true;
            ResultText(i, ErrorText(*error));
        }
        else
        {
            row.done = true;
            ResultText(i, Ui("已写入", "Saved", "保存済み"));
        }
        auto* title = table_.item(i, 0);
        title->setCheckState(Qt::Unchecked);
        title->setFlags(title->flags() & ~Qt::ItemIsUserCheckable);
        // 给停止、关闭及隐私通知留出处理机会，每部作品只有一个短事务。
        QTimer::singleShot(0, this,
                           [this, token = generation_]
                           {
                               if (token == generation_)
                               {
                                   Next();
                               }
                           });
        return;
    }
    if (row.terms.empty())
    {
        PrepareTerms(i);
        return;
    }
    auto& choice = row.choices[j];
    const auto& site = choice.site;
    const auto& term = row.terms.at(row.attempt);
    BatchQuery query(site, term.toStdString(), items_[i].game, row.current.revision, "");
    if (choice.box->currentIndex() > 0)
    {
        query.external_id = choice.box->currentData().toString().toStdString();
    }
    else if (row.current.external_ids.contains(site))
    {
        query.external_id = row.current.external_ids.at(site);
    }
    const bool searching = query.external_id.empty();
    if (searching && !items_[i].program.empty())
    {
        row.anchor.fields["aliases"] = items_[i].title + "\n" + query.title;
        progress_.setText(QString("%1  ·  %2/%3").arg(term).arg(row.attempt + 1).arg(row.terms.size()));
    }
    ResultText(i, Ui("正在匹配…", "Matching…", "照合中…"));
    RunAsync(
        *this,
        [library = library_, query, sources = sources_]
        {
            return BatchLookup(library, query, sources);
        },
        [this, i, j, searching, token = generation_](Result<Subjects> result)
        {
            if (token != generation_)
            {
                return;
            }
            auto& current = rows_[i];
            auto& selected = current.choices[j];
            auto* box = selected.box;
            if (const auto* error = std::get_if<Error>(&result))
            {
                selected.error = ErrorText(*error);
                box->setPlaceholderText(selected.error);
            }
            else if (searching)
            {
                selected.hits = std::get<Subjects>(std::move(result));
                std::ranges::stable_sort(selected.hits, std::greater<>(),
                                         [&](const Subject& item)
                                         {
                                             return CompareSubjects(current.anchor, item).Rank();
                                         });
                for (const auto& hit : selected.hits)
                {
                    box->addItem(SubjectLabel(hit, sources_.language).simplified(), Text(hit.external_id));
                }
                if (!selected.hits.empty())
                {
                    // 和单部作品一样，唯一的精确命中优先于其他相似标题。
                    if (quick_)
                    {
                        selected.exact =
                            UniqueTitleMatch(selected.hits, current.terms.at(current.attempt).toStdString());
                    }
                    box->setCurrentIndex(1 + static_cast<int>(selected.exact.value_or(0)));
                    Next();
                    return;
                }
            }
            else
            {
                selected.detail = std::move(std::get<Subjects>(result).front());
                if (box->count() == 1)
                {
                    box->addItem(SubjectLabel(selected.detail, sources_.language).simplified(),
                                 Text(selected.detail.external_id));
                    box->setCurrentIndex(1);
                }
            }
            queue_.pop_front();
            if (queue_.empty() || queue_.front().first != i)
            {
                if (searching && TryNextTerm(i))
                {
                    Next();
                    return;
                }
                for (auto& entry : current.choices)
                {
                    if (entry.box->currentIndex() < 0 && entry.error.isEmpty())
                    {
                        entry.error = Ui("没有候选", "No candidates", "候補なし");
                        entry.box->setPlaceholderText(entry.error);
                    }
                }
                Finish(i);
                if (table_.currentRow() == i)
                {
                    Preview();
                }
            }
            Next();
        });
}

void BatchDialog::Finish(int i)
{
    auto& row = rows_[i];
    items_[i].cover = QImage();
    Subjects subjects;
    QStringList errors;
    bool bound = true;
    for (std::size_t j = 0; j < row.choices.size(); ++j)
    {
        const auto& choice = row.choices[j];
        if (!choice.error.isEmpty())
        {
            errors << SourceName(choice.site) + " · " + choice.error;
        }
        if (!choice.detail.external_id.empty())
        {
            subjects.push_back(choice.detail);
            bound &= row.current.external_ids.contains(choice.detail.source);
        }
    }
    row.failed = !errors.isEmpty();
    row.patch =
        fill_ ? SelectFill(row.current, subjects, fields_, missing_.isChecked()) : std::move(subjects);
    auto* title = table_.item(i, 0);
    bool exact = false;
    if (quick_)
    {
        title->setText(Text(items_[i].title));
        if (Ready(i))
        {
            const auto& choice = row.choices.front();
            const auto index = static_cast<std::size_t>(choice.box->currentIndex() - 1);
            const auto& hit = choice.hits.at(index);
            // 既要核对搜索结果和详情，也要排除与本地版本冲突的候选。
            exact = choice.exact == index && hit.source == choice.detail.source &&
                    hit.external_id == choice.detail.external_id &&
                    CompareSubjects(hit, choice.detail).ConsistentTitle() &&
                    CompareSubjects(row.anchor, choice.detail).ConsistentTitle();
            if (!items_[i].program.empty())
            {
                title->setText(SubjectTitles(choice.detail, &hit, sources_.language).value(0, title->text()));
            }
        }
    }
    title->setFlags(title->flags().setFlag(Qt::ItemIsUserCheckable, Ready(i)));
    title->setCheckState(Ready(i) && (bound || exact) ? Qt::Checked : Qt::Unchecked);
    if (row.failed)
    {
        ResultText(i, errors.join("\n"));
    }
    else if (row.patch.empty())
    {
        ResultText(i, Ui("跳过 · 无可用改动", "Skipped · no changes", "変更なし"));
    }
    else if (exact)
    {
        ResultText(i, Ui("名称吻合 · 已预选", "Exact match · checked", "完全一致・選択済み"));
    }
    else
    {
        ResultText(i, bound ? Ui("已关联 · 待写入", "Linked · ready", "連携済み")
                            : Ui("待勾选确认", "Check to confirm", "要確認"));
    }
}

void BatchDialog::Preview()
{
    ++imageRequest_;
    cover_.clear();
    preview_.clear();
    const auto i = table_.currentRow();
    if (i < 0)
    {
        return;
    }
    const auto& row = rows_[i];
    QStringList lines;
    lines << items_[i].context << table_.item(i, 1)->text();
    if (!items_[i].program.empty() && !row.terms.empty())
    {
        lines << QString(Ui("检索词 · %1", "Search term · %1", "検索語 · %1")).arg(row.terms.at(row.attempt));
    }
    for (const auto& choice : row.choices)
    {
        const auto& detail = choice.detail;
        if (!detail.external_id.empty())
        {
            const bool namesakes =
                std::ranges::count_if(choice.hits,
                                      [&](const Subject& hit)
                                      {
                                          return CompareSubjects(row.anchor, hit).title == Evidence::Same;
                                      }) > 1;
            lines << "" << SourceName(detail.source) + " · " + SubjectLabel(detail, sources_.language)
                  << EvidenceText(CompareSubjects(row.anchor, detail), namesakes);
        }
    }
    const auto merged = MergeMetadata(row.current, order_, row.patch);
    if (!fill_)
    {
        lines << MetadataPreview(merged);
    }
    else
    {
        const auto describe = [](const Metadata& metadata, const std::string& field)
        {
            if (!metadata.fields.contains(field))
            {
                return QString("—");
            }
            const auto& value = metadata.fields.at(field);
            return SourceName(value.source) + " · " + Text(value.value);
        };
        for (const auto& key : FillFields())
        {
            lines << "" << FieldName(key) << "−  " + describe(row.current, key);
            for (const auto& patch : row.patch)
            {
                if (patch.fields.contains(key))
                {
                    lines << "+  " + SourceName(patch.source) + " · " + Text(patch.fields.at(key));
                }
            }
            lines << "→  " + describe(merged, key);
        }
    }
    preview_.setPlainText(lines.join("\n"));
    // 仅展示本轮候选带来的图片，不能借预览访问未勾选的旧来源。
    if (row.done || !merged.fields.contains("cover"))
    {
        return;
    }
    const auto& image = merged.fields.at("cover");
    if (!std::ranges::any_of(row.patch,
                             [&](const Subject& patch)
                             {
                                 return patch.source == image.source && patch.fields.contains("cover");
                             }))
    {
        return;
    }
    cover_.setText(Ui("正在获取封面…", "Loading cover…", "表紙を取得中…"));
    RunAsync(
        *this,
        [library = library_, game = items_[i].game, revision = row.current.revision, sources = sources_,
         image]
        {
            if (!game.empty() && std::holds_alternative<Error>(library.Show(game, revision)))
            {
                return QImage();
            }
            return ReadBatchCover(image, sources);
        },
        [this, i, token = imageRequest_](const QImage& image)
        {
            if (token != imageRequest_)
            {
                return;
            }
            if (image.isNull())
            {
                cover_.setText(Ui("封面不可用", "Cover unavailable", "表紙なし"));
                return;
            }
            if (!fill_)
            {
                items_[i].cover = image;
            }
            cover_.setPixmap(
                QPixmap::fromImage(image.scaled(300, 145, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
        });
}

void BatchDialog::Apply()
{
    for (int i = 0; i < table_.rowCount(); ++i)
    {
        auto& row = rows_[i];
        if (Ready(i) && table_.item(i, 0)->checkState() == Qt::Checked)
        {
            if (fill_)
            {
                queue_.emplace_back(i, -1);
            }
            else
            {
                items_[i].confirmed = row.patch;
                items_[i].title = table_.item(i, 0)->text().trimmed().toStdString();
            }
        }
        else if (!row.done && !row.failed)
        {
            ResultText(i, Ui("已跳过", "Skipped", "スキップ"));
        }
        items_[i].result = table_.item(i, 1)->text();
    }
    if (!fill_)
    {
        accept();
        return;
    }
    total_ = queue_.size();
    writing_ = true;
    Busy(true);
    Next();
}

void BatchDialog::Cancel()
{
    // 已发出的请求允许自然结束。丢弃迟到的结果，不再分派下一站或写入下一部作品。
    ++generation_;
    for (const auto& [i, j] : queue_)
    {
        auto& row = rows_[i];
        row.failed = true;
        row.patch.clear();
        auto* title = table_.item(i, 0);
        title->setCheckState(Qt::Unchecked);
        title->setFlags(title->flags() & ~Qt::ItemIsUserCheckable);
        ResultText(i, Ui("已取消", "Cancelled", "中止"));
    }
    if (table_.currentRow() >= 0 && rows_[table_.currentRow()].patch.empty())
    {
        Preview();
    }
    UpdateCounter();
    queue_.clear();
    writing_ = false;
    Busy(false);
    progress_.setText(
        Ui("已停止，已完成项保留。", "Stopped. Completed items kept.", "中止しました。完了分は保持します。"));
}
} // namespace

bool ReviewBatch(QWidget* parent, const Library& library, std::vector<BatchItem>& items, bool fill,
                 const ImportSources& sources, const std::string& quickSite)
{
    BatchDialog dialog(parent, library, items, fill, sources, quickSite);
    return dialog.exec() == QDialog::Accepted;
}

void ImportCovers::LoadNext(QWidget& owner, qsizetype index) const
{
    if (index >= games.size())
    {
        return;
    }
    const auto directory = PathText(library.File().parent_path());
    RunAsync(
        owner,
        [library = library, sources = sources, directory, entry = games.at(index)]
        {
            const auto& [id, revision] = entry;
            const auto result = library.GetMetadata(id);
            const auto* info = std::get_if<atri::Metadata>(&result);
            if (!info || info->revision != revision || !info->fields.contains("cover") ||
                QFileInfo::exists(CoverPath(directory, Text(id))))
            {
                return QImage();
            }
            return ReadBatchCover(info->fields.at("cover"), sources);
        },
        [*this, &owner, index, directory](const QImage& image)
        {
            // 请求期间玩家可能已经隐藏作品或自选了封面。窗口关闭时不再分派下一张。
            const auto& [id, revision] = games.at(index);
            if (!image.isNull() && !QFileInfo::exists(CoverPath(directory, Text(id))) &&
                std::holds_alternative<atri::Game>(library.Show(id, revision)) &&
                SaveCover(directory, Text(id), image))
            {
                saved();
            }
            LoadNext(owner, index + 1);
        });
}
