#include "import.hpp"
#include "application/discovery.hpp"
#include "application/recognition.hpp"
#include "application/sources.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "cover_preview.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "link_review.hpp"
#include "program.hpp"
#include "subject.hpp"
#include "ui.hpp"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

#include <algorithm>

using namespace atri;

QStringList ImportSearchTerms(const std::vector<std::string>& titles)
{
    QStringList terms;
    for (const auto& title : titles)
    {
        // Bangumi 可能把副标题前的连字符当成排除词。只处理检索副本，保留登记标题。
        auto term = QString::fromStdString(title).replace('_', ' ');
        if (term.contains(" -") && term.endsWith('-'))
        {
            term.chop(1);
            term.replace(" -", " ");
        }
        term = term.simplified();
        if (!term.isEmpty() && !terms.contains(term, Qt::CaseInsensitive))
        {
            terms << term;
        }
    }
    return terms;
}

namespace
{
QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

class ImportDialog : public QDialog
{
  public:
    ImportDialog(QWidget* parent, const Library& library, QSettings& settings, const ImportSources& sources);
    void Select(const QString& path, const QString& program = {});
    ImportResult outcome;
    void Manual()
    {
        ShowProgram(Candidate());
        title_.setFocus();
    }

  private:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void SetChoosingEnabled(bool enabled);
    void ShowPath(const QString& path, const QString& engine = QString());
    void AddProgram(const QString& path, const QString& detail);
    void ShowChoices(const std::vector<Candidate>& candidates);
    void ShowProgram(const Candidate& item);
    void FillTitle(const QStringList& titles);
    void ResetPreview(const Subject* match = nullptr);
    void ResetSearch();
    void Search(int attempt = 0);
    bool Mixed() const;
    QStringList SelectedSites() const;
    void ShowProgress();
    void ShowResults();
    void Preview(int row);
    void ShowSummary(const Subject& item, const Subject* match = nullptr);
    void LoadCover(const std::string& url);
    void UpdateLink();
    void Save(bool link);

    const Library& library_;
    ImportSources sources_;
    // 切换候选只作废详情和封面，同批其他站点的检索结果仍可追加。
    unsigned batchId_ = 0;
    QMap<QString, QString> progressBySite_;
    QSet<QString> available_;
    LinkReview* review_ = nullptr;
    QMenu sites_, existing_;
    QPushButton associate_;
    QLabel progress_;
    unsigned request_ = 0;
    bool autoSearch_ = false;
    QString folderPath_, program_, localTitle_;
    QList<QPair<QString, QString>> hiddenPrograms_;
    Subjects hits_;
    std::optional<Subject> subject_;
    QImage image_;
    // 子控件成员须先于所属容器析构，避免 Qt 重复释放。
    QWidget lookup_, results_, details_, fields_;
    QPushButton selectSites_, advanced_;
    QComboBox state_;
    QCheckBox saveRules_;
#ifdef Q_OS_WIN
    QCheckBox arguments_;
#endif
    QCheckBox reviewed_;
    QLabel heading_, hint_, status_, warning_;
    CoverPreview art_;
    QBoxLayout* detailLayout_;
    QPushButton choose_, folder_, manual_, search_, local_, link_, skipCover_, showTools_;
    QComboBox programs_, source_, query_;
    QLineEdit title_, edition_;
    QListWidget matches_;
    QPlainTextEdit preview_;
};

ImportDialog::ImportDialog(QWidget* parent, const Library& library, QSettings& settings,
                           const ImportSources& sources)
    : QDialog(parent), library_(library), sources_(sources)
{
    setProperty("libraryReport", true);
    setWindowTitle(Ui("添加作品", "Add game", "作品追加"));
    setAcceptDrops(true);
    setMinimumWidth(630);
    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(24, 22, 24, 22);
    page->setSpacing(12);
    for (auto* label : {&heading_, &hint_, &status_, &warning_})
    {
        label->setTextFormat(Qt::PlainText);
        label->setObjectName("caption");
        label->setWordWrap(true);
    }
    heading_.setObjectName("heading");
    heading_.setText(
        Ui("选择游戏程序或文件夹", "Choose a program or folder", "プログラムかフォルダーを選択"));
    hint_.setText(ScanHint());
    auto* top = new QHBoxLayout;
    choose_.setText(Ui("选择游戏程序…", "Choose game program…", "ゲームプログラムを選択…"));
    choose_.setObjectName("primary");
    folder_.setText(Ui("选择文件夹…", "Choose folder…", "フォルダーを選択…"));
    manual_.setText(Ui("手动建档", "Add manually", "手動で追加"));
    manual_.setObjectName("link");
    top->addWidget(&heading_, 1);
    top->addWidget(&choose_);
    top->addWidget(&folder_);
    top->addWidget(&manual_);
    page->addLayout(top);
    page->addWidget(&hint_);
    programs_.setObjectName("importPrograms");
    programs_.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    programs_.hide();
    showTools_.setObjectName("importShowTools");
    showTools_.hide();
    auto* choices = new QHBoxLayout;
    choices->addWidget(&programs_, 1);
    choices->addWidget(&showTools_, 0, Qt::AlignLeft);
    page->addLayout(choices);

    auto* lookup = new QHBoxLayout(&lookup_);
    lookup->setContentsMargins(0, 0, 0, 0);
    lookup->addWidget(new QLabel(Ui("资料来源", "Source", "情報源")));
    for (const auto& provider : MetadataSources())
    {
        source_.addItem(SourceName(provider.key), provider.key);
    }
    source_.setObjectName("importSource");
    source_.addItem(Ui("混合搜索", "Mixed search", "複数サイト検索"), "mixed");
    source_.addItem(Ui("离线添加", "Offline", "オフライン"), "offline");
    const auto previous = settings.value("import/source").toString();
    SelectMetadataSource(source_, previous == "mixed" ? "offline" : previous);
    lookup->addWidget(&source_, 1);
    selectSites_.setMenu(&sites_);
    selectSites_.setObjectName("importSites");
    const auto selected =
        settings.value("import/sites", QStringList() << defaultMetadataSource << "vndb").toStringList();
    for (const auto& provider : MetadataSources())
    {
        auto* site = sites_.addAction(SourceName(provider.key));
        site->setCheckable(true);
        site->setData(provider.key);
        site->setChecked(selected.contains(provider.key));
        connect(site, &QAction::toggled, this,
                [this, &settings]
                {
                    settings.setValue("import/sites", SelectedSites());
                    ResetSearch();
                });
    }
    lookup->addWidget(&selectSites_);
    query_.setObjectName("importQuery");
    title_.setObjectName("importTitle");
    matches_.setObjectName("importMatches");
    art_.setProperty("candidateCover", true);
    search_.setObjectName("importSearch");
    query_.setEditable(true);
    query_.setInsertPolicy(QComboBox::NoInsert);
    query_.setCompleter(nullptr);
    query_.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    query_.lineEdit()->setPlaceholderText(Ui("标题或 #条目ID", "Title or #ID", "タイトル・#ID"));
    query_.setToolTip(Ui("选择单一来源后输入 #123 或 #v123 可按条目 ID 查询",
                         "Choose one provider and enter #123 or #v123 for a direct lookup",
                         "取得元を選んで #123 または #v123 で検索"));
    search_.setText(Ui("搜索", "Search", "検索"));
    lookup->addWidget(&query_, 2);
    lookup->addWidget(&search_);
    advanced_.setObjectName("advancedImport");
    advanced_.setText(Ui("更换匹配与高级选项", "Change match and options", "候補変更と詳細設定"));
    advanced_.setCheckable(true);
    page->addWidget(&advanced_, 0, Qt::AlignLeft);
    page->addWidget(&lookup_);
    lookup_.hide();
    progress_.setTextFormat(Qt::PlainText);
    progress_.setWordWrap(true);
    progress_.setObjectName("importProgress");
    page->addWidget(&progress_);
    page->addWidget(&status_);

    auto* row = new QHBoxLayout(&results_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(14);
    matches_.setTextElideMode(Qt::ElideRight);
    matches_.setSpacing(3);
    matches_.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    matches_.setMinimumHeight(190);
    row->addWidget(&matches_, 1);
    detailLayout_ = new QVBoxLayout(&details_);
    detailLayout_->setContentsMargins(0, 0, 0, 0);
    detailLayout_->setSpacing(12);
    art_.setObjectName("caption");
    art_.setAlignment(Qt::AlignCenter);
    detailLayout_->addWidget(&art_);
    preview_.setReadOnly(true);
    // 小窗口里横幅下方仍要放得下标题、发行信息和简介首行。
    preview_.setMinimumHeight(4 * preview_.fontMetrics().lineSpacing() + 22);
    detailLayout_->addWidget(&preview_, 5);
    row->addWidget(&details_, 2);
    page->addWidget(&results_, 1);

    reviewed_.setObjectName("importReviewed");
    reviewed_.setText(Ui("匹配不唯一或信息有差异。我已核对所选作品和版本",
                         "Uncertain match. I have checked the selected game and edition",
                         "候補が曖昧です。選択した作品とバージョンを確認しました"));
    page->addWidget(&reviewed_);
    connect(&reviewed_, &QCheckBox::toggled, this, &ImportDialog::UpdateLink);

    auto* fields = new QHBoxLayout(&fields_);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->addWidget(new QLabel(Ui("作品标题", "Game title", "タイトル")));
    fields->addWidget(&title_, 3);
    auto* version = new QLabel(Ui("版本", "Edition", "バージョン"));
    fields->addWidget(version);
    AddStatuses(state_);
    state_.setAccessibleName(Ui("游玩状态", "Play status", "プレイ状態"));
    saveRules_.setText(Ui("添加后设置存档路径", "Set save paths after adding", "追加後に保存先を設定"));
    auto* extra = new QHBoxLayout;
    extra->addWidget(&state_);
    extra->addWidget(&saveRules_);
#ifdef Q_OS_WIN
    arguments_.setText(
        Ui("添加后设置启动参数", "Set launch arguments after adding", "追加後に起動引数を設定"));
    extra->addWidget(&arguments_);
#endif
    extra->addStretch();
    page->addLayout(extra);
    auto visibility = [this, version](bool open)
    {
        lookup_.setVisible(open && (!manual_.isHidden() || !program_.isEmpty()));
        edition_.setVisible(open);
        version->setVisible(open);
        state_.setVisible(open);
        saveRules_.setVisible(open && !program_.isEmpty());
#ifdef Q_OS_WIN
        arguments_.setVisible(open && !program_.isEmpty());
#endif
        ShowProgress();
    };
    connect(&advanced_, &QPushButton::toggled, this, visibility);
    visibility(false);
    fields->addWidget(&edition_, 1);
    page->addWidget(&fields_);
    fields_.hide();
    auto* duplicates = new QHBoxLayout;
    warning_.setText(Ui("库中有同名作品。直接添加会新建独立作品。",
                        "A game has this title. Adding creates a separate game.",
                        "同名作品があります。追加すると別作品になります。"));
    associate_.setObjectName("linkExisting");
    associate_.setText(Ui("关联已有作品…", "Link to existing game…", "既存作品に登録…"));
    associate_.setMenu(&existing_);
    duplicates->addWidget(&warning_, 1);
    duplicates->addWidget(&associate_);
    page->addLayout(duplicates);
    warning_.hide();
    associate_.hide();
    auto* actions = new QHBoxLayout;
    auto* cancel = new QPushButton(Ui("取消", "Cancel", "キャンセル"));
    local_.hide();
    link_.setText(Ui("确认添加并关联", "Add and link", "追加して連携"));
    link_.setObjectName("primary");
    skipCover_.setText(Ui("跳过封面", "Skip cover", "表紙をスキップ"));
    skipCover_.setObjectName("link");
    actions->addWidget(&skipCover_);
    actions->addStretch();
    actions->addWidget(cancel);
    actions->addWidget(&local_);
    actions->addWidget(&link_);
    page->addLayout(actions);
    for (auto* button : findChildren<QPushButton*>())
    {
        button->setAutoDefault(false);
    }
    // 避免输入框把拖入的文件夹 URL 当作标题或检索词。
    for (auto* edit : findChildren<QLineEdit*>())
    {
        edit->setAcceptDrops(false);
    }
    choose_.setFocus();
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(&choose_, &QPushButton::clicked, this,
            [this]
            {
                const auto path = QFileDialog::getOpenFileName(
                    this, choose_.text(), program_.isEmpty() ? folderPath_ : program_, ScanFilter(), nullptr,
                    QFileDialog::DontResolveSymlinks);
                if (!path.isEmpty())
                {
                    Select(path);
                }
            });
    connect(&folder_, &QPushButton::clicked, this,
            [this]
            {
                const auto path = QFileDialog::getExistingDirectory(this, folder_.text(), folderPath_);
                if (!path.isEmpty())
                {
                    Select(path);
                }
            });
    connect(&programs_, &QComboBox::activated, this,
            [this]
            {
                Select(folderPath_, programs_.currentData().toString());
            });
    connect(&showTools_, &QPushButton::clicked, this,
            [this]
            {
                // 就地展开，保留用户已修改的标题和资料，避免重新发起检索。
                const int current = programs_.currentIndex();
                for (const auto& [path, detail] : hiddenPrograms_)
                {
                    AddProgram(path, detail);
                }
                programs_.setCurrentIndex(current);
                programs_.show();
                programs_.setFocus();
                if (current < 0)
                {
                    status_.setText(Ui("请核对程序用途后再选择。",
                                       "Check what the program does before selecting it.",
                                       "用途を確認してから選択してください。"));
                }
                hiddenPrograms_.clear();
                showTools_.hide();
            });
    connect(&manual_, &QPushButton::clicked, this,
            [this]
            {
                ShowProgram(Candidate());
                title_.setFocus();
            });
    connect(&source_, &QComboBox::currentIndexChanged, this,
            [this, &settings]
            {
                // 记住勾选范围，但下一次添加仍需主动选择混合模式。
                if (!Mixed())
                {
                    settings.setValue("import/source", source_.currentData());
                }
                if (autoSearch_ && !Mixed())
                {
                    Search();
                }
                else
                {
                    ResetSearch();
                }
            });
    connect(&query_, &QComboBox::editTextChanged, this,
            [this]
            {
                autoSearch_ = false;
                ResetSearch();
            });
    connect(&query_, &QComboBox::activated, this,
            [this]
            {
                // 手动点选候选名也要尊重用户选词，即使选中的仍是当前项。
                autoSearch_ = false;
                Search();
            });
    connect(query_.lineEdit(), &QLineEdit::returnPressed, &search_, &QPushButton::click);
    connect(&search_, &QPushButton::clicked, this,
            [this]
            {
                Search();
            });
    connect(&matches_, &QListWidget::currentRowChanged, this, &ImportDialog::Preview);
    connect(&skipCover_, &QPushButton::clicked, this,
            [this]
            {
                ++request_;
                art_.hide();
                skipCover_.hide();
                UpdateLink();
            });
    connect(&local_, &QPushButton::clicked, this,
            [this]
            {
                Save(false);
            });
    connect(&link_, &QPushButton::clicked, this,
            [this]
            {
                Save(true);
            });
    ResetSearch();
}

void ImportDialog::dragEnterEvent(QDragEnterEvent* event)
{
    const auto urls = event->mimeData()->urls();
    if (urls.size() == 1 && urls.front().isLocalFile() && choose_.isEnabled())
    {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

void ImportDialog::dropEvent(QDropEvent* event)
{
    event->setDropAction(Qt::CopyAction);
    event->accept();
    Select(event->mimeData()->urls().front().toLocalFile());
}

void ImportDialog::SetChoosingEnabled(bool enabled)
{
    choose_.setEnabled(enabled);
    folder_.setEnabled(enabled);
    programs_.setEnabled(enabled);
    showTools_.setEnabled(enabled);
    source_.setEnabled(enabled);
    selectSites_.setEnabled(enabled);
}

void ImportDialog::Select(const QString& path, const QString& program)
{
    const QFileInfo file(path);
    const bool folder = file.isDir();
    if (!folder && program.isEmpty() && !CanScanProgram(file))
    {
        QMessageBox::information(this, brandName, ScanHint());
        return;
    }
    if (program.isEmpty())
    {
        folderPath_ = folder ? path : QString();
        programs_.clear();
        programs_.hide();
        hiddenPrograms_.clear();
        showTools_.hide();
    }
    const bool scanning = folder && program.isEmpty();
    autoSearch_ = false;
    program_.clear();
    lookup_.setVisible(advanced_.isChecked());
    choose_.show();
    folder_.show();
    heading_.setText(scanning ? Ui("查找启动程序", "Finding programs", "プログラムを検索")
                              : Ui("识别游戏程序", "Detecting game", "作品を検出"));
    localTitle_.clear();
    SetChoosingEnabled(false);
    manual_.hide();
    local_.hide();
    ShowPath(path);
    fields_.hide();
    warning_.hide();
    associate_.hide();
    existing_.clear();
    ResetSearch();
    status_.setText(scanning ? Ui("正在扫描游戏文件夹…", "Scanning game folder…", "フォルダーを検索中…")
                             : Ui("正在识别程序…", "Reading program information…", "プログラムを確認中…"));
    RunAsync(
        *this,
        [library = library_, root = FilePath(path), selected = FilePath(program)]
        {
            return DiscoverGame(library, root, selected, true);
        },
        [this, scanning](const Result<ScanResult>& result)
        {
            SetChoosingEnabled(true);
            if (const auto* error = std::get_if<Error>(&result))
            {
                manual_.show();
                status_.setText(ErrorText(*error));
                return;
            }
            const auto& candidates = std::get<ScanResult>(result).candidates;
            if (scanning && !candidates.empty())
            {
                ShowChoices(candidates);
                if (candidates.front().requires_selection)
                {
                    return;
                }
            }
            if (candidates.empty() || !candidates.front().installation_id.empty())
            {
                manual_.show();
                status_.setText(
                    scanning
                        ? Ui("未发现可添加的启动程序。已登记的程序会被跳过。可直接选择 .exe。",
                             "No new programs found. Registered programs are skipped. Try choosing an .exe.",
                             "追加できるプログラムがありません。登録済みのものは除外されます。.exe "
                             "を選択してください。")
                        : Ui("程序已登记或不可用，请选择其他程序。",
                             "Already registered or unavailable. Choose another program.",
                             "登録済みまたは利用できません。別のプログラムを選択してください。"));
                return;
            }
            ShowProgram(candidates.front());
        });
}

void ImportDialog::ShowPath(const QString& path, const QString& engine)
{
    // 多个程序共用同一文件夹，相对路径由下方的程序列表显示。
    const QDir root(folderPath_);
    auto display = path;
    if (!folderPath_.isEmpty() && !root.dirName().isEmpty())
    {
        display = root.dirName();
        if (path != folderPath_ && programs_.count() < 2)
        {
            display += "/" + root.relativeFilePath(QDir::fromNativeSeparators(path));
        }
    }
    const auto prefix = engine.isEmpty() ? QString() : engine + "  ·  ";
    hint_.setTextInteractionFlags(Qt::TextSelectableByMouse);
    hint_.setText(hint_.fontMetrics().elidedText(prefix + QDir::toNativeSeparators(display), Qt::ElideMiddle,
                                                 width() - 48));
    hint_.setToolTip(QDir::toNativeSeparators(path).toHtmlEscaped());
}

void ImportDialog::AddProgram(const QString& path, const QString& detail)
{
    auto label =
        QDir::toNativeSeparators(QDir(folderPath_).relativeFilePath(QDir::fromNativeSeparators(path)));
    if (!detail.isEmpty())
    {
        label += "  ·  " + detail;
    }
    programs_.addItem(label, path);
    programs_.setItemData(programs_.count() - 1, path.toHtmlEscaped(), Qt::ToolTipRole);
}

void ImportDialog::ShowChoices(const std::vector<Candidate>& candidates)
{
    for (const auto& item : candidates)
    {
        const auto path = Text(item.executable);
        const auto detail = item.auxiliary ? QString(Ui("疑似维护工具", "Possible utility", "ツールの可能性"))
                                           : Text(item.engine);
        if (item.HiddenByDefault())
        {
            hiddenPrograms_.append({path, detail});
        }
        else
        {
            AddProgram(path, detail);
        }
    }
    showTools_.setText(QString(Ui("显示全部程序（已隐藏 %1 个）", "Show all programs (%1 hidden)",
                                  "すべてのプログラムを表示（非表示 %1 件）"))
                           .arg(hiddenPrograms_.size()));
    showTools_.setVisible(!hiddenPrograms_.empty());
    if (!candidates.front().requires_selection)
    {
        programs_.setCurrentIndex(0);
        return;
    }
    heading_.setText(Ui("选择启动程序", "Choose the game executable", "起動プログラムを選択"));
    programs_.setPlaceholderText(Ui("请选择启动程序…", "Choose a program…", "起動プログラムを選択…"));
    programs_.setCurrentIndex(-1);
    if (programs_.count() == 0)
    {
        manual_.show();
        status_.setText(Ui(
            "根目录中未找到可预选的程序。点“显示全部程序”可查看子目录程序和疑似维护工具。",
            "No game program found at the top level. Show all programs to see subfolders and possible "
            "utilities.",
            "直下に起動候補がありません。すべて表示するとサブフォルダー内のプログラムやツールも選べます。"));
        return;
    }
    programs_.show();
    programs_.setFocus();
    status_.setText(Ui("请选择这部作品的启动程序。", "Choose the program that starts this game.",
                       "この作品の起動プログラムを選択してください。"));
}

void ImportDialog::ShowProgram(const Candidate& item)
{
    program_ = Text(item.executable);
    const bool manual = program_.isEmpty();
    heading_.setText(manual ? Ui("手动建档", "Add manually", "手動で追加")
                            : Ui("核对作品信息", "Review game", "作品情報を確認"));
    if (manual)
    {
        showTools_.hide();
        hint_.setToolTip(QString());
        hint_.setText(Ui("填写作品标题，稍后可关联程序和资料。",
                         "Enter a title. Link a program and metadata later.",
                         "タイトルを入力します。プログラムや情報は後から登録できます。"));
    }
    else
    {
        ShowPath(program_, Text(item.engine));
    }
    manual_.hide();
    choose_.setVisible(!manual);
    folder_.setVisible(!manual);
    programs_.setVisible(!manual && programs_.count() > 1);
    lookup_.setVisible(!manual && advanced_.isChecked());
    saveRules_.setVisible(!manual && advanced_.isChecked());
#ifdef Q_OS_WIN
    arguments_.setVisible(!manual && advanced_.isChecked());
#endif
    if (!manual)
    {
        choose_.setText(Ui("更换程序…", "Change program…", "プログラムを変更…"));
        choose_.setObjectName("");
        choose_.style()->polish(&choose_);
    }
    const auto terms = ImportSearchTerms(item.suggested_titles);
    autoSearch_ = !terms.empty();
    localTitle_ = Text(item.title);
    title_.setText(localTitle_);
    edition_.setText(manual || item.edition == "默认版" ? Ui("默认版", "Default", "通常版")
                                                        : Text(item.edition));
    fields_.show();
    local_.show();
    local_.setText(manual ? Ui("确认添加", "Add game", "追加")
                          : Ui("仅本地添加", "Add locally", "ローカルのみ追加"));
    {
        QSignalBlocker block(query_);
        query_.clear();
        query_.addItems(terms);
        if (!autoSearch_)
        {
            query_.setEditText(localTitle_);
        }
    }
    existing_.clear();
    if (!item.matching_games.empty() && CanLinkProgram(QFileInfo(program_)))
    {
        for (const auto& id : item.matching_games)
        {
            const auto result = library_.Show(id);
            const auto* game = std::get_if<Game>(&result);
            if (!game)
            {
                continue;
            }
            QStringList editions;
            for (const auto& edition : game->editions)
            {
                editions << Text(edition.name);
            }
            const auto label = Text(game->title) + "  ·  " + editions.join(" / ");
            auto display = fontMetrics().elidedText(label.simplified(), Qt::ElideRight, 440);
            existing_.addAction(display.replace("&", "&&") + "  ·  " + Text(id).left(8), this,
                                [this, id]
                                {
                                    // 只带入程序路径。当前候选的联网资料和封面尚未获准写入已有作品。
                                    outcome.existingId = id;
                                    outcome.program = program_;
                                    accept();
                                });
        }
    }
    warning_.setVisible(!item.matching_games.empty());
    associate_.setVisible(!existing_.isEmpty());
    if (!autoSearch_)
    {
        ResetSearch();
        status_.setVisible(!manual);
        status_.setText(Ui("未识别到可靠的作品名，请核对程序和标题。",
                           "Check the program and title before searching.",
                           "検索前にプログラムとタイトルを確認してください。"));
        return;
    }
    Search();
}

void ImportDialog::FillTitle(const QStringList& titles)
{
    if (!title_.isModified())
    {
        title_.setText(titles.value(0, localTitle_));
    }
}

void ImportDialog::ResetPreview(const Subject* match)
{
    ++request_;
    subject_.reset();
    image_ = QImage();
    art_.clear();
    art_.hide();
    link_.hide();
    skipCover_.hide();
    reviewed_.hide();
    reviewed_.setChecked(false);
    if (match)
    {
        ShowSummary(*match);
    }
    else
    {
        details_.hide();
        preview_.clear();
        FillTitle(QStringList());
    }
}

bool ImportDialog::Mixed() const
{
    return source_.currentData() == "mixed";
}

QStringList ImportDialog::SelectedSites() const
{
    QStringList selected;
    for (const auto* site : sites_.actions())
    {
        if (site->isChecked())
        {
            selected << site->data().toString();
        }
    }
    return selected;
}

void ImportDialog::ShowProgress()
{
    const auto sites = SelectedSites();
    selectSites_.setVisible(Mixed());
    selectSites_.setText(QString(Ui("站点 (%1)", "Sites (%1)", "サイト (%1)")).arg(sites.size()));
    QStringList lines;
    for (const auto& site : sites)
    {
        auto line = SourceName(site.toStdString());
        if (progressBySite_.contains(site))
        {
            line += " · " + progressBySite_[site];
        }
        lines << line;
    }
    progress_.setVisible(Mixed() && !lookup_.isHidden());
    progress_.setText(lines.isEmpty()
                          ? Ui("请先勾选站点。", "Select sites first.", "サイトを選択してください。")
                          : lines.join("     "));
}

void ImportDialog::ResetSearch()
{
    ++batchId_;
    progressBySite_.clear();
    available_.clear();
    ShowProgress();
    ResetPreview();
    matches_.clear();
    hits_.clear();
    results_.hide();
    status_.show();
    const bool online = source_.currentData() != "offline";
    const bool ready = online && !program_.isEmpty();
    query_.setVisible(ready);
    search_.setVisible(ready);
    search_.setEnabled(ready && !query_.currentText().trimmed().isEmpty() &&
                       (!Mixed() || !SelectedSites().isEmpty()));
    const bool localOnly = !online || program_.isEmpty();
    if (localOnly != (local_.objectName() == "primary"))
    {
        local_.setObjectName(localOnly ? "primary" : "");
        local_.style()->polish(&local_);
    }
    if (localOnly && isVisible())
    {
        adjustSize();
    }
    if (Mixed() && ready)
    {
        status_.setText(Ui("核对勾选的站点后点击搜索。只发送检索词。",
                           "Check sites, then search. Only the term is sent.",
                           "サイトを確認して検索してください。検索語のみ送信します。"));
        return;
    }
    status_.setText(!online ? Ui("只读取本地信息，不联网。", "Local detection only. No network requests.",
                                 "ローカル検出のみ。通信しません。")
                    : ready ? Ui("可修改检索词或从下拉列表中选择其他名称。",
                                 "Edit the search term or choose another detected name.",
                                 "検索語を変更するか別の候補名を選択できます。")
                            : Ui("选定程序后将用识别出的标题自动检索，不上传路径或文件。",
                                 "Auto-search uses the detected title. Paths and files stay local.",
                                 "検出したタイトルで自動検索します。パスやファイルは送信されません。"));
}

void ImportDialog::Search(int attempt)
{
    if (autoSearch_)
    {
        const QSignalBlocker block(query_);
        query_.setCurrentIndex(attempt);
    }
    ResetSearch();
    if (!search_.isEnabled())
    {
        return;
    }
    const int limit = autoSearch_ ? std::min(maxSearchTitles, query_.count()) : 1;
    status_.setText(attempt == 0 ? Ui("正在搜索，可直接在本地添加…", "Searching… You can add locally now.",
                                      "検索中… ローカルのみ追加もできます。")
                                 : QString(Ui("正在尝试其他名称（%1/%2）…", "Trying another title (%1/%2)…",
                                              "別のタイトルで検索中（%1/%2）…"))
                                       .arg(attempt + 1)
                                       .arg(limit));
    search_.setEnabled(false);
    const auto term = query_.currentText().trimmed().toStdString();
    if (!Mixed() && query_.lineEdit()->isModified() && term.starts_with("#"))
    {
        const auto source = source_.currentData().toString().toStdString();
        const auto id = ParseExternalId(source, term.substr(1));
        search_.setEnabled(true);
        if (!ValidExternalId(source, id))
        {
            status_.setText(
                Ui("请核对来源与条目 ID", "Check the provider and ID", "取得元と ID を確認してください"));
            return;
        }
        hits_.emplace_back(source, id);
        matches_.addItem(SourceName(source) + " · " + Text(id));
        ShowResults();
        return;
    }
    const auto sites = Mixed() ? SelectedSites() : QStringList(source_.currentData().toString());
    // 单核环境也允许各站独立完成，详情与图片继续用默认线程池。
    static QThreadPool searches;
    searches.setMaxThreadCount(static_cast<int>(MetadataSources().size()));
    for (const auto& site : sites)
    {
        progressBySite_[site] = Ui("搜索中", "Searching", "検索中");
        RunAsync(
            *this,
            [search = sources_.search, source = site.toStdString(), term,
             typed = query_.lineEdit()->isModified()]
            {
                return search(source, typed ? term : TitleQuery(source, term));
            },
            [this, token = batchId_, site, term, attempt, limit,
             siteCount = sites.size()](Result<Subjects> result)
            {
                if (token != batchId_)
                {
                    return;
                }
                search_.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    progressBySite_[site] =
                        error->code == "SOURCE_TOKEN_REQUIRED"
                            ? Ui("缺少令牌，已跳过", "Skipped, token required", "トークンなし、スキップ")
                            : ErrorText(*error);
                    if (!Mixed())
                    {
                        status_.setText(ErrorText(*error));
                    }
                }
                else
                {
                    available_.insert(site);
                    auto& hits = std::get<Subjects>(result);
                    progressBySite_[site] = QString::number(hits.size());
                    // 所有站点都成功返回空列表才换词。超时或缺少令牌不能当成没有匹配。
                    if (hits.empty() && hits_.empty() && available_.size() == siteCount &&
                        attempt + 1 < limit)
                    {
                        Search(attempt + 1);
                        return;
                    }
                    const auto exact = UniqueTitleMatch(hits, term);
                    for (std::size_t i = 0; i < hits.size(); ++i)
                    {
                        auto label = SubjectLabel(hits[i], sources_.language);
                        if (Mixed())
                        {
                            label.prepend(SourceName(hits[i].source) + "  ·  ");
                        }
                        if (exact == i)
                        {
                            label += Ui("  ·  名称匹配", "  ·  Title match", "  ·  タイトル一致");
                        }
                        hits_.push_back(std::move(hits[i]));
                        auto* hit = new QListWidgetItem(label, &matches_);
                        hit->setData(Qt::UserRole, exact == i);
                        hit->setToolTip(label.toHtmlEscaped());
                    }
                }
                ShowProgress();
                if (review_)
                {
                    review_->Update(progress_.text(), available_, hits_);
                }
                if (!hits_.empty() && results_.isHidden())
                {
                    ShowResults();
                }
                else if (hits_.empty() && (Mixed() || std::holds_alternative<Subjects>(result)))
                {
                    status_.setText(Ui("暂无结果。可更换检索词或仅在本地添加。",
                                       "No results yet. Try another term or add locally.",
                                       "候補なし。検索語を変えるかローカルのみ追加できます。"));
                }
            },
            &searches);
    }
    ShowProgress();
}

void ImportDialog::ShowResults()
{
    results_.show();
    // 从紧凑的选择窗口展开，给标题栏和任务栏留出空间。
    const auto bounds = screen()->availableGeometry().adjusted(12, 40, -12, -12);
    const auto target = size().expandedTo(QSize(1080, 720)).boundedTo(bounds.size());
    if (!isMaximized() && target != size())
    {
        QRect area(QPoint(), target);
        area.moveCenter(geometry().center());
        area.moveLeft(std::clamp(area.left(), bounds.left(), bounds.right() - target.width() + 1));
        area.moveTop(std::clamp(area.top(), bounds.top(), bounds.bottom() - target.height() + 1));
        setGeometry(area);
    }
    // 保留站点排序。首项与手选条目走同一条预览路径，关联仍要单独确认。
    if (matches_.currentRow() < 0)
    {
        matches_.setCurrentRow(0);
    }
}

void ImportDialog::Preview(int row)
{
    const auto* match = row >= 0 && static_cast<std::size_t>(row) < hits_.size() ? &hits_[row] : nullptr;
    ResetPreview(match);
    if (!match)
    {
        return;
    }
    status_.setText(Ui("正在获取条目详情…", "Loading details…", "詳細を取得中…"));
    RunAsync(
        *this,
        [fetch = sources_.fetch, site = match->source, id = match->external_id]
        {
            return fetch(site, id);
        },
        [this, token = request_, row](Result<Subject> result)
        {
            if (token != request_)
            {
                return;
            }
            const auto& hit = hits_[row];
            if (const auto* error = std::get_if<Error>(&result))
            {
                status_.setText(ErrorText(*error));
            }
            else
            {
                subject_ = std::get<Subject>(std::move(result));
                ShowSummary(*subject_, &hit);
                // 首项只用于预览。即使检索词唯一命中，也要防止详情换成续作或不同发行版。
                const auto match = CompareSubjects(hit, *subject_);
                const bool exact = matches_.item(row)->data(Qt::UserRole).toBool();
                reviewed_.setVisible(!exact || match.title != Evidence::Same || match.differentOriginal ||
                                     match.differentEdition || match.developer == Evidence::Different ||
                                     match.release == Evidence::Different);
                status_.setText(QString(Ui("将关联 %1  ·  %2，请核对条目和版本。",
                                           "Review the edition and entry before linking %1  ·  %2.",
                                           "%1  ·  %2 に連携します。作品とバージョンをご確認ください。"))
                                    .arg(SourceName(subject_->source), Text(subject_->external_id)));
                link_.setText(Mixed() ? Ui("核对多站关联…", "Review links…", "複数サイトを確認…")
                                      : Ui("确认添加并关联", "Add and link", "追加して連携"));
                link_.show();
            }
            // 详情可能提供更清晰的封面。搜索图只作预览后备，不把搜索结果当作已核对的详情。
            const auto& fields =
                subject_ && subject_->fields.contains("cover") ? subject_->fields : hit.fields;
            const auto cover = fields.find("cover");
            if (cover != fields.end())
            {
                LoadCover(cover->second);
            }
            UpdateLink();
        });
}

void ImportDialog::ShowSummary(const Subject& item, const Subject* match)
{
    const auto titles = SubjectTitles(item, match, sources_.language);
    FillTitle(titles);
    auto description = SubjectField(item, "description");
    if (description.isEmpty() && match)
    {
        description = SubjectField(*match, "description");
    }
    auto text = titles.join("  ·  ");
    const auto info = SubjectSummary(item, {"developer", "released", "edition"});
    if (!info.isEmpty())
    {
        text += "\n" + info;
    }
    preview_.setPlainText((text + "\n\n" + description).trimmed());
    details_.show();
}

void ImportDialog::LoadCover(const std::string& url)
{
    detailLayout_->setDirection(QBoxLayout::TopToBottom);
    detailLayout_->setStretch(0, 0);
    art_.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    art_.setText(Ui("正在获取封面…", "Loading cover…", "表紙を取得中…"));
    art_.show();
    skipCover_.setVisible(subject_.has_value());
    RunAsync(
        *this,
        [cover = sources_.cover, url]
        {
            const auto bytes = cover(url);
            const auto* data = std::get_if<std::string>(&bytes);
            return data ? DecodeCover(*data) : QImage();
        },
        [this, token = request_](const QImage& image)
        {
            if (token != request_)
            {
                return;
            }
            skipCover_.hide();
            UpdateLink();
            if (image.isNull())
            {
                art_.setText(Ui("封面获取失败，可稍后重试。", "Cover unavailable. Retry later.",
                                "表紙を取得できません。後で再試行できます。"));
                return;
            }
            image_ = image;
            const bool wide = image.width() > image.height();
            detailLayout_->setDirection(wide ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
            detailLayout_->setStretch(0, wide ? 10 : 4);
            art_.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
            art_.setPixmap(QPixmap::fromImage(image));
        });
}

void ImportDialog::UpdateLink()
{
    link_.setEnabled(subject_ && skipCover_.isHidden() && (reviewed_.isHidden() || reviewed_.isChecked()));
}

void ImportDialog::Save(bool link)
{
    if (title_.text().trimmed().isEmpty() || edition_.text().trimmed().isEmpty())
    {
        status_.setText(Ui("请填写标题和版本。", "Enter a title and edition.",
                           "タイトルとバージョンを入力してください。"));
        status_.show();
        return;
    }
    Subjects subjects;
    auto title = title_.text().trimmed().toStdString();
    QImage cover;
    if (link && (!subject_ || !link_.isEnabled()))
    {
        return;
    }
    if (link)
    {
        if (Mixed())
        {
            LinkReview review(this, sources_, ReadSourceOrder(library_.File()), *subject_, image_,
                              title_.text(), title_.isModified());
            review_ = &review;
            review.Update(progress_.text(), available_, hits_);
            const auto action = review.exec();
            review_ = nullptr;
            if (action != QDialog::Accepted)
            {
                return;
            }
            subjects = review.Confirmed();
            title = review.Title();
            cover = review.cover;
        }
        else
        {
            subjects.push_back(*subject_);
            cover = image_;
        }
    }
    const auto result =
        library_.Add(title, edition_.text().trimmed().toStdString(), FilePath(program_), "", subjects);
    if (const auto* error = std::get_if<Error>(&result))
    {
        status_.setText(
            error->code == "BINDING_CONFLICT"
                ? Ui("该条目已关联其他作品。请核对候选，或在已有作品中选择“关联程序”。",
                     "This entry is already linked. Check the result or use Link program on the existing "
                     "game.",
                     "連携済みの作品です。候補を確認するか既存作品の「プログラム登録」を使ってください。")
                : ErrorText(*error));
        status_.show();
        return;
    }
    outcome.id = std::get<Game>(result).id;
    outcome.cover = cover;
    outcome.saveRules = saveRules_.isChecked() && !program_.isEmpty();
#ifdef Q_OS_WIN
    outcome.launchArguments = arguments_.isChecked() && !program_.isEmpty();
#endif
    if (state_.currentIndex() > 0)
    {
        GameChanges changes;
        changes.status = state_.currentData().toString().toStdString();
        changes.expected_revision = std::get<Game>(result).revision;
        const auto updated = library_.Update(outcome.id, changes);
        if (const auto* error = std::get_if<Error>(&updated))
        {
            QMessageBox::warning(
                this, brandName,
                Ui("已添加，状态未保存。", "Game added without status. ", "追加済み、状態は未保存です。") +
                    ErrorText(*error));
        }
    }
    accept();
}
} // namespace

ImportResult ImportGame(QWidget* parent, const Library& library, QSettings& settings, const QString& path,
                        const ImportSources& sources, bool manual)
{
    ImportDialog dialog(parent, library, settings, sources);
    if (manual)
    {
        dialog.Manual();
    }
    else if (!path.isEmpty())
    {
        dialog.Select(path);
    }
    return dialog.exec() == QDialog::Accepted ? dialog.outcome : ImportResult();
}

void LibraryWindow::AddGame(const QString& path, bool manual)
{
    const auto result =
        ImportGame(this, library_, settings_, path, ImportSources(PreferredLanguage(settings_)), manual);
    if (!result.existingId.empty())
    {
        OpenGame(result.existingId);
        // 隐私或库发生变化时，刷新可能自动选中另一部作品。
        if (Current() && Current()->id == result.existingId)
        {
            EditGame(Action::Install, result.program);
        }
        return;
    }
    if (result.id.empty())
    {
        return;
    }
    if (!result.cover.isNull() && !SaveCover(directory_, Text(result.id), result.cover))
    {
        Report(Error(9, "COVER_FAILED",
                     Ui("作品已添加，封面未保存。请检查档案目录。",
                        "Game added. Cover not saved. Check the profile folder.",
                        "作品は追加されましたが、表紙を保存できません。フォルダーを確認してください。")));
    }
    OpenGame(result.id);
    if (result.saveRules && Current() && Current()->id == result.id)
    {
        ShowSaves("", SaveAction::Rules);
    }
#ifdef Q_OS_WIN
    if (result.launchArguments && Current() && Current()->id == result.id)
    {
        gameMenu_->findChild<QAction*>("ui.launchArguments")->trigger();
    }
#endif
    Notify(*this, Ui("已添加作品", "Game added", "作品を追加しました"));
}
