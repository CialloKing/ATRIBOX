#include "application/discovery.hpp"
#include "application/recognition.hpp"
#include "application/sources.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

#include <algorithm>

using namespace atri;

namespace
{
QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

QString Field(const Subject& item, const char* name)
{
    const auto found = item.fields.find(name);
    return found == item.fields.end() ? QString() : Text(found->second);
}

QString Summary(const Subject& item, std::initializer_list<const char*> fields)
{
    QStringList parts;
    for (const auto* field : fields)
    {
        const auto text = Field(item, field).simplified();
        if (!text.isEmpty() && !parts.contains(text))
        {
            parts << text;
        }
    }
    return parts.join("  ·  ");
}

class ImportDialog : public QDialog
{
  public:
    ImportDialog(QWidget* parent, const Library& library, QSettings& settings);
    void Select(const QString& path);
    std::string savedId;
    QImage savedCover;

  private:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void ShowProgram(const Candidate& item);
    void ResetPreview();
    void ResetSearch();
    void Search();
    void Preview(int row);
    void ShowSubject(Subject item);
    void Save(bool link);

    const Library& library_;
    // 切换程序、检索词、站点或候选后，旧请求即使晚到也不能参与本次登记。
    unsigned request_ = 0;
    bool autoSearch_ = false;
    QString program_, localTitle_;
    std::optional<Subject> subject_;
    QImage image_;
    QWidget lookup_, results_, details_, fields_;
    QLabel heading_, hint_, status_, art_, warning_;
    QPushButton choose_, manual_, search_, local_, link_, skipCover_;
    QComboBox source_, query_;
    QLineEdit path_, title_, edition_;
    QListWidget matches_;
    QPlainTextEdit preview_;
};

ImportDialog::ImportDialog(QWidget* parent, const Library& library, QSettings& settings)
    : QDialog(parent), library_(library)
{
    setProperty("libraryReport", true);
    setWindowTitle(Ui("添加作品", "Add game", "作品追加"));
    setAcceptDrops(true);
    setMinimumWidth(630);
    auto* page = new QVBoxLayout(this);
    page->setContentsMargins(24, 22, 24, 22);
    page->setSpacing(14);
    for (auto* label : {&heading_, &hint_, &status_, &art_, &warning_})
    {
        label->setTextFormat(Qt::PlainText);
        label->setObjectName("caption");
        label->setWordWrap(true);
    }
    heading_.setObjectName("heading");
    heading_.setText(Ui("从游戏程序添加", "Add from a program", "プログラムから追加"));
    page->addWidget(&heading_);
    hint_.setText(Ui("选择或拖入 .exe 程序或 .lnk 快捷方式，自动识别标题和版本。",
                     "Choose or drop an .exe or .lnk to detect the title and edition.",
                     ".exe または .lnk を選択するかドロップして、タイトルとバージョンを検出します。"));
    page->addWidget(&hint_);
    auto* top = new QHBoxLayout;
    path_.setReadOnly(true);
    path_.hide();
    top->addWidget(&path_, 1);
    choose_.setText(Ui("选择游戏程序…", "Choose game program…", "ゲームプログラムを選択…"));
    choose_.setObjectName("primary");
    manual_.setText(Ui("手动建档", "Add manually", "手動で追加"));
    manual_.setObjectName("link");
    top->addWidget(&choose_);
    top->addWidget(&manual_);
    page->addLayout(top);

    auto* lookup = new QHBoxLayout(&lookup_);
    lookup->setContentsMargins(0, 0, 0, 0);
    lookup->addWidget(new QLabel(Ui("资料来源", "Source", "情報源")));
    for (const auto& provider : MetadataSources())
    {
        source_.addItem(provider.name, provider.key);
    }
    source_.addItem(Ui("离线添加", "Offline", "オフライン"), "offline");
    source_.setCurrentIndex(std::max(0, source_.findData(settings.value("import/source", "bangumi"))));
    lookup->addWidget(&source_, 1);
    query_.setEditable(true);
    query_.setInsertPolicy(QComboBox::NoInsert);
    query_.setCompleter(nullptr);
    query_.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    query_.lineEdit()->setPlaceholderText(Ui("检索词", "Search term", "検索語"));
    search_.setText(Ui("搜索", "Search", "検索"));
    lookup->addWidget(&query_, 2);
    lookup->addWidget(&search_);
    page->addWidget(&lookup_);
    page->addWidget(&status_);

    auto* row = new QHBoxLayout(&results_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(14);
    matches_.setTextElideMode(Qt::ElideRight);
    matches_.setSpacing(3);
    matches_.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    matches_.setMinimumHeight(174);
    row->addWidget(&matches_, 4);
    auto* detail = new QHBoxLayout(&details_);
    detail->setContentsMargins(0, 0, 0, 0);
    art_.setFixedSize(120, 160);
    art_.setAlignment(Qt::AlignCenter);
    detail->addWidget(&art_);
    preview_.setReadOnly(true);
    detail->addWidget(&preview_, 1);
    row->addWidget(&details_, 5);
    page->addWidget(&results_, 1);

    auto* fields = new QHBoxLayout(&fields_);
    fields->setContentsMargins(0, 0, 0, 0);
    fields->addWidget(new QLabel(Ui("作品标题", "Game title", "タイトル")));
    fields->addWidget(&title_, 3);
    fields->addWidget(new QLabel(Ui("版本", "Edition", "バージョン")));
    fields->addWidget(&edition_, 1);
    page->addWidget(&fields_);
    fields_.hide();
    page->addWidget(&warning_);
    warning_.hide();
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
    choose_.setFocus();
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(&choose_, &QPushButton::clicked, this,
            [this]
            {
                const auto path = QFileDialog::getOpenFileName(
                    this, choose_.text(), program_,
                    Ui("启动程序 (*.exe *.lnk)", "Programs (*.exe *.lnk)", "プログラム (*.exe *.lnk)"),
                    nullptr, QFileDialog::DontResolveSymlinks);
                if (!path.isEmpty())
                {
                    Select(path);
                }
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
                settings.setValue("import/source", source_.currentData());
                if (autoSearch_)
                {
                    Search();
                }
                else
                {
                    ResetSearch();
                }
            });
    connect(&query_, &QComboBox::editTextChanged, this, &ImportDialog::ResetSearch);
    connect(&query_, &QComboBox::activated, this, &ImportDialog::Search);
    connect(query_.lineEdit(), &QLineEdit::returnPressed, &search_, &QPushButton::click);
    connect(&search_, &QPushButton::clicked, this, &ImportDialog::Search);
    connect(&matches_, &QListWidget::currentRowChanged, this, &ImportDialog::Preview);
    connect(&skipCover_, &QPushButton::clicked, this,
            [this]
            {
                ++request_;
                art_.hide();
                skipCover_.hide();
                link_.setEnabled(true);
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

void ImportDialog::Select(const QString& path)
{
    const QFileInfo file(path);
    const auto suffix = file.suffix().toLower();
    if (!file.isFile() || (suffix != "exe" && suffix != "lnk"))
    {
        QMessageBox::information(this, "AtriBox",
                                 Ui("请选择 .exe 或 .lnk 文件。", "Choose an .exe or .lnk file.",
                                    ".exe または .lnk を選択してください。"));
        return;
    }
    autoSearch_ = false;
    program_.clear();
    lookup_.show();
    choose_.show();
    hint_.hide();
    heading_.setText(Ui("从游戏程序添加", "Add from a program", "プログラムから追加"));
    localTitle_.clear();
    choose_.setEnabled(false);
    manual_.setEnabled(false);
    source_.setEnabled(false);
    local_.hide();
    path_.hide();
    fields_.hide();
    warning_.hide();
    ResetSearch();
    status_.setText(Ui("正在识别程序…", "Reading program information…", "プログラムを確認中…"));
    ScanOptions options;
    options.root = path.toStdWString();
    RunAsync(
        *this,
        [library = library_, options]
        {
            return Discover(library, options);
        },
        [this](const Result<ScanResult>& result)
        {
            choose_.setEnabled(true);
            manual_.setEnabled(true);
            manual_.show();
            source_.setEnabled(true);
            if (const auto* error = std::get_if<Error>(&result))
            {
                status_.setText(Text(error->message));
                return;
            }
            const auto& candidates = std::get<ScanResult>(result).candidates;
            if (candidates.size() != 1 || !candidates.front().installation_id.empty())
            {
                status_.setText(Ui("程序已登记或不可用，请选择其他程序。",
                                   "Already registered or unavailable. Choose another program.",
                                   "登録済みまたは利用できません。別のプログラムを選択してください。"));
                return;
            }
            ShowProgram(candidates.front());
        });
}

void ImportDialog::ShowProgram(const Candidate& item)
{
    program_ = Text(item.executable);
    const bool manual = program_.isEmpty();
    heading_.setText(manual ? Ui("手动建档", "Add manually", "手動で追加")
                            : Ui("核对作品信息", "Review game", "作品情報を確認"));
    hint_.setVisible(manual || !item.engine.empty());
    hint_.setText(manual ? Ui("填写作品标题，稍后可关联程序和资料。",
                              "Enter a title. Link a program and metadata later.",
                              "タイトルを入力します。プログラムや情報は後から登録できます。")
                         : Text(item.engine));
    path_.setText(QDir::toNativeSeparators(program_));
    path_.setToolTip(path_.text().toHtmlEscaped());
    path_.setVisible(!manual);
    manual_.hide();
    choose_.setVisible(!manual);
    lookup_.setVisible(!manual);
    if (!manual)
    {
        choose_.setText(Ui("更换程序…", "Change program…", "プログラムを変更…"));
        choose_.setObjectName("");
        choose_.style()->polish(&choose_);
    }
    autoSearch_ = !item.suggested_titles.empty();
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
        for (const auto& suggestion : item.suggested_titles)
        {
            // Bangumi 搜索可能把副标题前的连字符当成排除词。只处理检索副本，保留登记标题。
            auto term = Text(suggestion).replace('_', ' ');
            if (term.contains(" -") && term.endsWith('-'))
            {
                term.chop(1);
                term.replace(" -", " ");
            }
            query_.addItem(term.simplified());
        }
        if (!autoSearch_)
        {
            query_.setEditText(localTitle_);
        }
    }
    warning_.setVisible(!item.matching_games.empty());
    warning_.setText(Ui("库中有同名作品。这里会新建作品，追加安装请在已有作品中选择“关联程序”。",
                        "A game has this title. This creates a separate game. Use Link program on the "
                        "existing game to add an installation.",
                        "同名作品があります。別作品として追加します。インストールの追加には既存作品の「プログ"
                        "ラム登録」を使ってください。"));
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

void ImportDialog::ResetPreview()
{
    ++request_;
    subject_.reset();
    image_ = QImage();
    details_.hide();
    art_.clear();
    preview_.clear();
    link_.hide();
    skipCover_.hide();
    if (!title_.isModified())
    {
        title_.setText(localTitle_);
    }
}

void ImportDialog::ResetSearch()
{
    ResetPreview();
    matches_.clear();
    results_.hide();
    status_.show();
    const bool online = source_.currentData() != "offline";
    const bool ready = online && !program_.isEmpty();
    query_.setVisible(ready);
    search_.setVisible(ready);
    search_.setEnabled(ready && !query_.currentText().trimmed().isEmpty());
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
    status_.setText(!online ? Ui("只读取本地信息，不联网。", "Local detection only. No network requests.",
                                 "ローカル検出のみ。通信しません。")
                    : ready ? Ui("可修改检索词或从下拉列表中选择其他名称。",
                                 "Edit the search term or choose another detected name.",
                                 "検索語を変更するか別の候補名を選択できます。")
                            : Ui("选定程序后将用识别出的标题自动检索，不上传路径或文件。",
                                 "Auto-search uses the detected title. Paths and files stay local.",
                                 "検出したタイトルで自動検索します。パスやファイルは送信されません。"));
}

void ImportDialog::Search()
{
    ResetSearch();
    if (!search_.isEnabled())
    {
        return;
    }
    status_.setText(Ui("正在搜索，可直接在本地添加…", "Searching… You can add locally now.",
                       "検索中… ローカルのみ追加もできます。"));
    search_.setEnabled(false);
    const auto term = query_.currentText().trimmed().toStdString();
    RunAsync(
        *this,
        [site = source_.currentData().toString().toStdString(), term]
        {
            return SearchSubjects(site, term);
        },
        [this, token = request_, term](const Result<Subjects>& result)
        {
            if (token != request_)
            {
                return;
            }
            search_.setEnabled(true);
            if (const auto* error = std::get_if<Error>(&result))
            {
                status_.setText(Text(error->message));
                return;
            }
            const auto& matches = std::get<Subjects>(result);
            if (matches.empty())
            {
                status_.setText(Ui("没有匹配的作品。可换个名称或来源重试，也可仅本地添加。",
                                   "No results. Try another name or source, or add locally.",
                                   "該当なし。名前や情報源を変更するか、ローカルのみ追加できます。"));
                return;
            }
            for (const auto& item : matches)
            {
                const auto label = Summary(item, {"original", "name_cn", "english"}) + "\n" +
                                   Text(item.external_id) + "   " + Summary(item, {"released", "developer"});
                auto* hit = new QListWidgetItem(label, &matches_);
                hit->setData(Qt::UserRole, Text(item.external_id));
                hit->setToolTip(label.toHtmlEscaped());
            }
            results_.show();
            resize(std::max(width(), 820), std::max(height(), 492));
            status_.setText(Ui("请选择要关联的条目，或仅本地添加。",
                               "Select a result to preview, or add locally.",
                               "連携する作品を選択するか、ローカルのみ追加します。"));
            if (const auto exact = UniqueTitleMatch(matches, term))
            {
                matches_.setCurrentRow(static_cast<int>(*exact));
            }
        });
}

void ImportDialog::Preview(int row)
{
    ResetPreview();
    if (row < 0)
    {
        return;
    }
    status_.setText(Ui("正在获取条目详情…", "Loading details…", "詳細を取得中…"));
    RunAsync(
        *this,
        [site = source_.currentData().toString().toStdString(),
         id = matches_.item(row)->data(Qt::UserRole).toString().toStdString()]
        {
            return FetchSubject(site, id);
        },
        [this, token = request_](Result<Subject> result)
        {
            if (token != request_)
            {
                return;
            }
            if (const auto* error = std::get_if<Error>(&result))
            {
                status_.setText(Text(error->message));
                return;
            }
            ShowSubject(std::get<Subject>(std::move(result)));
        });
}

void ImportDialog::ShowSubject(Subject item)
{
    subject_ = std::move(item);
    const auto& subject = *subject_;
    const auto original = Field(subject, "original");
    if (!title_.isModified())
    {
        title_.setText((original.isEmpty() ? Field(subject, "name_cn") : original).simplified());
    }
    status_.setText(QString(Ui("将关联 %1  ·  %2，请核对条目和版本。",
                               "Review the edition and entry before linking %1  ·  %2.",
                               "%1  ·  %2 に連携します。作品とバージョンをご確認ください。"))
                        .arg(source_.currentText(), Text(subject.external_id)));
    preview_.setPlainText((Summary(subject, {"original", "name_cn", "english"}) + "\n" +
                           Summary(subject, {"developer", "released", "edition"}) + "\n\n" +
                           Field(subject, "description"))
                              .trimmed());
    details_.show();
    link_.show();
    const bool cover = subject.fields.contains("cover");
    link_.setEnabled(!cover);
    art_.setVisible(cover);
    skipCover_.setVisible(cover);
    if (!cover)
    {
        return;
    }
    art_.setText(Ui("正在获取封面…", "Loading cover…", "表紙を取得中…"));
    RunAsync(
        *this,
        [url = subject.fields.at("cover")]
        {
            const auto bytes = FetchCover(url);
            const auto* data = std::get_if<std::string>(&bytes);
            return data ? DecodeCover(*data) : QImage();
        },
        [this, token = request_](const QImage& image)
        {
            if (token != request_)
            {
                return;
            }
            link_.setEnabled(true);
            skipCover_.hide();
            if (image.isNull())
            {
                art_.setText(Ui("封面获取失败，可稍后重试。", "Cover unavailable. Retry later.",
                                "表紙を取得できません。後で再試行できます。"));
                return;
            }
            image_ = image;
            art_.setPixmap(
                QPixmap::fromImage(image).scaled(art_.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
        });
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
    const auto result =
        library_.Add(title_.text().trimmed().toStdString(), edition_.text().trimmed().toStdString(),
                     program_.toStdWString(), "", link ? subject_ : std::nullopt);
    if (const auto* error = std::get_if<Error>(&result))
    {
        status_.setText(
            error->code == "BINDING_CONFLICT"
                ? Ui("该条目已关联其他作品。请核对候选，或在已有作品中选择“关联程序”。",
                     "This entry is already linked. Check the result or use Link program on the existing "
                     "game.",
                     "連携済みの作品です。候補を確認するか既存作品の「プログラム登録」を使ってください。")
                : Text(error->message));
        status_.show();
        return;
    }
    savedId = std::get<Game>(result).id;
    if (link)
    {
        savedCover = image_;
    }
    accept();
}
} // namespace

void LibraryWindow::AddGame(const QString& path)
{
    ImportDialog dialog(this, library_, settings_);
    if (!path.isEmpty())
    {
        dialog.Select(path);
    }
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }
    if (!dialog.savedCover.isNull() && !SaveCover(directory_, Text(dialog.savedId), dialog.savedCover))
    {
        Report(Error(9, "COVER_FAILED",
                     Ui("作品已添加，封面未保存。请检查档案目录。",
                        "Game added. Cover not saved. Check the profile folder.",
                        "作品は追加されましたが、表紙を保存できません。フォルダーを確認してください。")));
    }
    ClearFilters();
    Refresh(dialog.savedId);
}
