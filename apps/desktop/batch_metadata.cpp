#include "batch_metadata.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "components/layouts.hpp"
#include "components/widgets.hpp"
#include "subject.hpp"

#include <QDialog>
#include <QFileInfo>
#include <QHeaderView>
#include <QScrollBar>
#include <QSignalBlocker>

#include <algorithm>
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

constexpr int coverRole = Qt::UserRole + 1;
const QSize thumbnailSize(72, 56);

QIcon Thumbnail(const QImage& image)
{
    return QPixmap::fromImage(image.scaled(thumbnailSize * 2, Qt::KeepAspectRatio, Qt::SmoothTransformation));
}

class CandidateBox final : public QComboBox
{
  public:
    CandidateBox(const std::string& site, const ImportSources& sources, QCache<QString, QImage>& images)
        : site_(site), sources_(sources), images_(images)
    {
        setObjectName("batchCandidates");
        setMaxVisibleItems(6);
    }

    void showPopup() override
    {
        view()->setIconSize(thumbnailSize);
        connect(view()->verticalScrollBar(), &QScrollBar::valueChanged, this, &CandidateBox::LoadNext,
                Qt::UniqueConnection);
        QComboBox::showPopup();
        LoadNext();
    }

  private:
    void LoadNext()
    {
        // 仅为展开列表中可见的候选逐张取图，避免扫描时下载整库所有搜索结果。
        if (loading_ || !view()->isVisible())
        {
            return;
        }
        for (int i = 1; i < count(); ++i)
        {
            const auto url = itemData(i, coverRole).toString();
            if (url.isEmpty() || !itemIcon(i).isNull() ||
                !view()->visualRect(model()->index(i, 0)).intersects(view()->viewport()->rect()))
            {
                continue;
            }
            if (const auto* cached = images_.object(url))
            {
                setItemIcon(i, Thumbnail(*cached));
                continue;
            }
            loading_ = true;
            setItemData(i, QVariant(), coverRole);
            RunAsync(
                *this,
                [image = MetadataValue(url.toStdString(), site_), sources = sources_]
                {
                    return ReadBatchCover(image, sources);
                },
                [this, i, url](const QImage& image)
                {
                    // 同一候选的详情图可能先返回，保留已有的清晰封面。
                    if (!image.isNull() && itemIcon(i).isNull())
                    {
                        images_.insert(url, new QImage(image));
                        setItemIcon(i, Thumbnail(image));
                    }
                    loading_ = false;
                    LoadNext();
                });
            return;
        }
    }

    std::string site_;
    const ImportSources& sources_;
    QCache<QString, QImage>& images_;
    bool loading_ = false;
};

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

// 搜索图只供核对，不能把搜索结果当作详情写回资料字段。
MetadataValue SearchCover(const std::vector<Choice>& choices, const SourceOrder& order)
{
    for (const auto& site : order.at("cover"))
    {
        const auto choice = std::ranges::find(choices, site, &Choice::site);
        if (choice == choices.end() || choice->box->currentIndex() <= 0)
        {
            continue;
        }
        const auto id = choice->box->currentData().toString().toStdString();
        const auto hit = std::ranges::find(choice->hits, id, &Subject::external_id);
        if (hit != choice->hits.end() && hit->source == site && hit->fields.contains("cover") &&
            (choice->detail.external_id == id || !choice->error.isEmpty()))
        {
            return MetadataValue(hit->fields.at("cover"), site);
        }
    }
    return MetadataValue();
}

} // namespace

struct BatchReview::Row
{
    bool quick = false;
    Metadata current;
    Subject anchor;
    QStringList terms;
    int attempt = 0;
    std::vector<Choice> choices;
    Subjects patch;
    MetadataValue searchCover;
    bool failed = false;
    bool done = false;
};

BatchReview::~BatchReview() = default;

BatchReview::BatchReview(QWidget* parent, const Library& library, std::vector<BatchItem>& items, bool fill,
                         const ImportSources& sources, int resultColumn)
    : QWidget(parent), resultColumn_(resultColumn), library_(library), items_(items), rows_(items.size()),
      fill_(fill), sources_(sources), order_(ReadSourceOrder(library.File())), menu_(this),
      candidateImages_(6)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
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
        }
    }
    tools->addWidget(&sitesButton_);
    sitesButton_.setVisible(fill_);
    start_.setText(Ui("联网预览", "Preview online", "オンライン確認"));
    start_.setObjectName("batchLookup");
    start_.setEnabled(false);
    tools->addWidget(&start_);
    start_.setVisible(fill_);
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
    auto* hint = desktop::Caption(
        Ui("仅向选中站点发送标题或条目 ID。逐行选择候选或跳过，核对后勾选作品。",
           "Only titles or IDs go to chosen sites. Check each game after reviewing or skipping candidates.",
           "選択サイトへタイトルまたは ID のみ送信。候補を選び作品をチェックしてください。"));
    layout->addWidget(hint);
    hint->setVisible(fill_);
    auto* body = desktop::Columns(fill_ ? "fillPanes" : "scanPanes");
    layout->addWidget(body, 1);
    table_.setObjectName("batchResults");
    table_.setColumnCount(2);
    table_.setHorizontalHeaderLabels(QStringList()
                                     << Ui("作品", "Game", "作品") << Ui("结果", "Result", "結果"));
    table_.setColumnWidth(0, 210);
    table_.setColumnWidth(1, 180);
    desktop::SetupRowPreview(table_);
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
    table_.setMinimumWidth(280);
    body->addWidget(&table_);
    detail_ = new QVBoxLayout;
    auto* panel = desktop::Pane(detail_);
    panel->setMinimumWidth(180);
    body->addWidget(panel);
    desktop::RememberWidths(*body, PathText(library.File().parent_path() / "desktop.ini"),
                            QList<int>() << 750 << (fill_ ? 500 : 250));
    cover_.setObjectName("batchCover");
    cover_.setProperty("candidateCover", true);
    cover_.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    cover_.setAlignment(Qt::AlignCenter);
    desktop::SetupMessage(cover_, desktop::TextRole::Caption);
    cover_.hide();
    detail_->addWidget(&cover_, 1);
    preview_.setReadOnly(true);
    preview_.setObjectName("batchPreview");
    detail_->addWidget(&preview_, 1);
    auto* actions = new QHBoxLayout;
    layout->addLayout(actions);
    desktop::SetupMessage(progress_);
    actions->addWidget(&progress_, 1);
    SetRole(counter_, desktop::TextRole::Caption);
    actions->addWidget(&counter_);
    connect(&clock_, &QTimer::timeout, this, &BatchReview::UpdateCounter);
    auto* closeButton = desktop::Button(Ui("关闭", "Close", "閉じる"));
    actions->addWidget(closeButton);
    closeButton->setVisible(fill_);
    apply_.setText(Ui("确认写入勾选项", "Apply checked", "選択分を書き込む"));
    apply_.setObjectName("batchConfirm");
    SetRole(apply_, desktop::ButtonRole::Primary);
    actions->addWidget(&apply_);
    apply_.setVisible(fill_);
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
    connect(&stop_, &QPushButton::clicked, this, &BatchReview::Cancel);
    connect(&apply_, &QPushButton::clicked, this, &BatchReview::Apply);
    connect(closeButton, &QPushButton::clicked, this,
            [this]
            {
                closeRequested();
            });
    Busy(false);
    if (fill_)
    {
        table_.setCurrentCell(0, 0);
        InspectPage(0);
    }
}

void BatchReview::Reset(int count)
{
    // 重扫后行号可能已复用，旧的检索和封面回调都不能再访问清单。
    ++generation_;
    queue_.clear();
    ClearPreview();
    shown_ = -1;
    const QSignalBlocker block(&table_);
    retry_.hide();
    for (int i = 0; i < table_.rowCount(); ++i)
    {
        ClearMatch(i);
    }
    table_.setRowCount(0);
    rows_.clear();
    items_.clear();
    candidateImages_.clear();

    active_.clear();
    sites_.clear();
    counter_.clear();
    progress_.clear();
    sitesButton_.hide();
    start_.hide();
    Busy(false);
    rows_.resize(count);
    items_.resize(count);
    table_.setRowCount(count);
}

void BatchReview::ClearMatch(int i)
{
    for (auto& choice : rows_[i].choices)
    {
        delete choice.box;
    }
    rows_[i] = Row();
    items_[i] = BatchItem();
    if (retry_.isVisible() && !std::ranges::any_of(active_,
                                                   [this](int id)
                                                   {
                                                       return rows_[id].failed;
                                                   }))
    {
        retry_.hide();
    }
    if (shown_ == i)
    {
        ClearPreview();
        shown_ = -1;
    }
}

const Subjects& BatchReview::SubjectsFor(int i) const
{
    return rows_[i].patch;
}

void BatchReview::Match(const QList<int>& rows, const QString& site)
{
    active_ = rows;
    sites_.clear();
    quick_ = site != "mixed";
    for (auto* action : menu_.actions())
    {
        action->setChecked(quick_ && action->data() == site);
    }
    sitesButton_.setVisible(!quick_);
    sitesButton_.setEnabled(!quick_);
    start_.setVisible(!quick_);
    start_.setEnabled(false);
    retry_.hide();
    counter_.clear();
    if (quick_)
    {
        Start(false);
    }
    else
    {
        total_ = 0;
        Busy(true);
        progress_.setText(
            Ui("请选择站点后联网预览", "Choose sites to preview online", "サイトを選択して検索"));
    }
}

void BatchReview::InspectPage(int first)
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
}

void BatchReview::ResultText(int i, const QString& text)
{
    auto* cell = table_.item(i, resultColumn_);
    const auto result = rows_[i].quick && items_[i].preferSteam ? "Steam · " + text : text;
    cell->setText(result);
    cell->setToolTip(result.toHtmlEscaped());
}

void BatchReview::Inspect(int i)
{
    auto& row = rows_[i];
    row = Row();
    row.quick = quick_;
    items_[i].cover = QImage();
    auto* title = table_.item(i, 0);
    title->setCheckState(Qt::Unchecked);
    title->setFlags(title->flags() & ~Qt::ItemIsUserCheckable);
    auto& item = items_[i];
    {
        const QSignalBlocker block(&table_);
        title->setText(Text(item.title));
    }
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
    row.terms = item.terms;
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

bool BatchReview::Ready(int i) const
{
    const auto& row = rows_[i];
    return !row.done && !row.failed && !row.patch.empty();
}

void BatchReview::Busy(bool busy)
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
    stop_.setVisible(fill_ || busy);
    retry_.setVisible(fill_ || (!busy && started &&
                                std::ranges::any_of(active_,
                                                    [this](int i)
                                                    {
                                                        return rows_[i].failed;
                                                    })));
    stop_.setEnabled(busy);
    table_.setEnabled(!writing_);
    retry_.setEnabled(!busy && started && std::ranges::any_of(rows_, &Row::failed));
    apply_.setEnabled(!busy && started);
    if (!fill_ && (started || !busy))
    {
        sitesButton_.hide();
        start_.hide();
    }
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
    if (!fill_ && busyChanged)
    {
        busyChanged(busy);
    }
}

void BatchReview::Start(bool retry)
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
                if (!fill_)
                {
                    continue;
                }
                const auto col = table_.columnCount();
                table_.insertColumn(col);
                table_.setHorizontalHeaderItem(col, new QTableWidgetItem(site->text()));
                table_.setColumnWidth(col, 210);
            }
        }
    }
    if (!fill_)
    {
        // 站点选择期间允许取消，只有真正开始检索才替换原有结果。
        ClearPreview();
    }
    if (fill_ && !retry)
    {
        for (int i = 0; i < table_.rowCount(); ++i)
        {
            active_.append(i);
        }
    }
    for (int i : active_)
    {
        auto& row = rows_[i];
        if (row.done || (retry && !row.failed))
        {
            continue;
        }
        if (!fill_)
        {
            const QSignalBlocker block(&table_);
            if (prepare)
            {
                prepare(i);
            }
            for (const auto& choice : row.choices)
            {
                delete choice.box;
            }
            Inspect(i);
        }
        else if (retry)
        {
            for (int j = 2; j < table_.columnCount(); ++j)
            {
                table_.removeCellWidget(i, j);
            }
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
            auto& site = row.choices[j].site;
            site = row.quick && items_[i].preferSteam ? "steam" : sites_[j];
            auto* box = fill_ ? new QComboBox : new CandidateBox(site, sources_, candidateImages_);
            box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            box->addItem(Ui("跳过此站", "Skip site", "除外"));
            box->setCurrentIndex(-1);
            if (fill_)
            {
                table_.setCellWidget(i, j + 2, box);
            }
            else
            {
                detail_->insertWidget(j, box);
                box->setVisible(i == table_.currentRow());
            }
            row.choices[j].box = box;
            const auto name = SourceName(site);
            box->setToolTip(name);
            box->setAccessibleName(name);
            if (!fill_)
            {
                box->setPlaceholderText(name);
                box->setItemText(0, name + " · " + box->itemText(0));
            }
            connect(box, &QComboBox::activated, this,
                    [this, i, j, box](int index)
                    {
                        if (rows_[i].done || rows_[i].choices[j].box != box)
                        {
                            return;
                        }
                        table_.setCurrentCell(i, 0, QItemSelectionModel::NoUpdate);
                        auto& choice = rows_[i].choices[j];
                        choice.error.clear();
                        choice.detail = Subject();
                        if (index > 0)
                        {
                            // 详情返回之前，切换行或迟到的图片都不能再展示上一个候选。
                            ClearPreview();
                            rows_[i].patch.clear();
                            rows_[i].searchCover = MetadataValue();
                            items_[i].cover = QImage();
                            preview_.setPlainText(
                                Ui("正在获取条目详情…", "Loading details…", "詳細を取得中…"));
                            queue_.emplace_back(i, j);
                            total_ = 1;
                            Busy(true);
                            Next();
                        }
                        else
                        {
                            Busy(true);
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

void BatchReview::PrepareTerms(int i)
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

bool BatchReview::TryNextTerm(int i)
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

void BatchReview::Next()
{
    if (queue_.empty())
    {
        UpdateCounter();
        if (fill_)
        {
            const auto failed = std::ranges::count_if(rows_, &Row::failed);
            const auto completed = std::ranges::count_if(rows_, &Row::done);
            const auto pending =
                std::ranges::count_if(rows_,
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
        }
        else
        {
            progress_.clear();
        }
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
                    const auto label = SubjectLabel(hit, sources_.language).simplified();
                    box->addItem(fill_ || current.quick ? label : SourceName(selected.site) + " · " + label,
                                 Text(hit.external_id));
                    if (!fill_ && hit.source == selected.site && hit.fields.contains("cover"))
                    {
                        // 先留出缩略图的位置，图片返回时不移动鼠标下的选项。
                        const auto index = box->count() - 1;
                        box->setItemData(index, SubjectField(hit, "cover"), coverRole);
                        box->setItemData(index, QSize(230, thumbnailSize.height() + 4), Qt::SizeHintRole);
                    }
                }
                if (!selected.hits.empty())
                {
                    // 和单部作品一样，唯一的精确命中优先于其他相似标题。
                    if (current.quick)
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

void BatchReview::Finish(int i)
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
    if (!fill_)
    {
        row.searchCover = SearchCover(row.choices, order_);
    }
    auto* title = table_.item(i, 0);
    bool exact = false;
    // 预览回填和手动改名走不同路径，避免触发扫描清单的失效逻辑。
    const QSignalBlocker block(&table_);
    if (row.quick)
    {
        title->setText(Text(items_[i].title));
        if (Ready(i))
        {
            const auto& choice = row.choices.front();
            const auto index = static_cast<std::size_t>(choice.box->currentIndex() - 1);
            const auto& hit = choice.hits.at(index);
            // 既要核对搜索结果和详情，也要排除与本地版本冲突的候选。
            exact = items_[i].allowPreselect && choice.exact == index && hit.source == choice.detail.source &&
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
        ResultText(i, Ui("名称吻合", "Exact match", "完全一致"));
    }
    else
    {
        ResultText(i, bound ? Ui("已关联 · 待写入", "Linked · ready", "連携済み")
                            : Ui("请核对候选", "Review match", "要確認"));
    }
}

void BatchReview::ClearPreview()
{
    ++imageRequest_;
    cover_.clear();
    cover_.hide();
    preview_.clear();
}

void BatchReview::Preview()
{
    ClearPreview();
    const auto i = table_.currentRow();
    if (!fill_ && shown_ != i)
    {
        if (shown_ >= 0)
        {
            for (const auto& choice : rows_[shown_].choices)
            {
                choice.box->hide();
            }
        }
        shown_ = i;
        if (i >= 0)
        {
            for (const auto& choice : rows_[i].choices)
            {
                choice.box->show();
            }
        }
    }
    if (i < 0)
    {
        return;
    }
    const auto& row = rows_[i];
    if (!table_.item(i, resultColumn_))
    {
        return;
    }
    QStringList lines;
    lines << items_[i].context << table_.item(i, resultColumn_)->text();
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
    if (!fill_ && row.patch.empty() && row.searchCover.value.empty())
    {
        preview_.setPlainText(lines.join("\n"));
        return;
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
    if (row.done)
    {
        return;
    }
    auto image = row.searchCover;
    if (merged.fields.contains("cover"))
    {
        image = merged.fields.at("cover");
        if (!std::ranges::any_of(row.patch,
                                 [&](const Subject& patch)
                                 {
                                     return patch.source == image.source && patch.fields.contains("cover");
                                 }))
        {
            return;
        }
    }
    if (image.value.empty())
    {
        return;
    }
    cover_.show();
    auto& saved = items_[i].cover;
    if (!fill_ && saved.isNull() && Ready(i))
    {
        if (const auto* cached = candidateImages_.object(Text(image.value)))
        {
            saved = *cached;
        }
    }
    if (!saved.isNull())
    {
        cover_.setPixmap(QPixmap::fromImage(saved));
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
        [this, i, token = imageRequest_, site = image.source](const QImage& image)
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
                auto& choices = rows_[i].choices;
                const auto choice = std::ranges::find(choices, site, &Choice::site);
                if (choice != choices.end())
                {
                    choice->box->setItemIcon(choice->box->currentIndex(), Thumbnail(image));
                }
                if (Ready(i))
                {
                    items_[i].cover = image;
                }
            }
            cover_.setPixmap(QPixmap::fromImage(image));
        });
}

void BatchReview::Apply()
{
    for (int i = 0; i < table_.rowCount(); ++i)
    {
        auto& row = rows_[i];
        if (Ready(i) && table_.item(i, 0)->checkState() == Qt::Checked)
        {
            queue_.emplace_back(i, -1);
        }
        else if (!row.done && !row.failed)
        {
            ResultText(i, Ui("已跳过", "Skipped", "スキップ"));
        }
    }
    total_ = queue_.size();
    writing_ = true;
    Busy(true);
    Next();
}

void BatchReview::Cancel()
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

void ReviewBatch(QWidget* parent, const Library& library, std::vector<BatchItem>& items,
                 const ImportSources& sources)
{
    QDialog dialog(parent);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("批量补全资料", "Fill metadata", "資料の一括補完"));
    dialog.resize(1060, 620);
    auto* layout = new QVBoxLayout(&dialog);
    BatchReview review(&dialog, library, items, true, sources);
    review.closeRequested = [&dialog]
    {
        dialog.reject();
    };
    layout->addWidget(&review);
    dialog.exec();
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
