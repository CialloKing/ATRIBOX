#include "library_window.hpp"

#include "application/journal.hpp"
#include "application/presets.hpp"
#include "application/privacy.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "game_list.hpp"
#include "sync.hpp"
#include "ui.hpp"
#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QPixmapCache>
#include <QPropertyAnimation>
#include <QStyle>
#include <QStyleHints>
#include <QTimer>

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QFileInfo>
#include <QFocusEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSplitter>
#include <QTextDocument>
#include <QVBoxLayout>

namespace
{
using namespace atri;

const auto libraryStyle = R"qss(
    QWidget { font-family: "Microsoft YaHei UI"; font-size: 14px; color: #203652; }
    #window, QListWidget, QScrollArea { background: #f5f8fc; border: none; }
    #header { background: white; border-bottom: 1px solid #e0e9f3; }
    QSplitter::handle { background: #dce5f0; }
    QSplitter::handle:hover { background: #368ceb; }
    #panel { background: white; border-left: 1px solid #e0e9f3; }
    #brand { font: bold 23px "Segoe UI"; color: #1b3557; }
    #heading { font-size: 22px; font-weight: bold; }
    #title { font-size: 20px; font-weight: bold; }
    #caption { color: #607894; font-size: 13px; }
    #small { color: #607894; font: 12px "Consolas"; }
    #empty { color: #5a7697; font-size: 16px; }
    #link, #editCover { color: #1e6cc4; border: none; padding: 0 4px; min-height: 26px; }
    #link:hover, #editCover:hover { background: #ebf4ff; }
    QMenu { background: white; border: 1px solid #dce5f0; padding: 4px; }
    QMenu::item { padding: 7px 18px; }
    QMenu::item:selected { background: #e6f2ff; }
    QLineEdit, QPushButton, QComboBox {
        border: 1px solid #dce5f0; background: white; border-radius: 7px;
        padding: 0 12px; min-height: 34px;
    }
    QLineEdit { selection-background-color: #368ceb; }
    /* 箭头区和右内边距合计保持 28px，外框只由下拉框绘制。 */
    QComboBox { padding-right: 4px; }
    QComboBox::drop-down { border: none; width: 24px; }
    QComboBox::down-arrow {
        width: 8px; height: 4px;
        background: qconicalgradient(cx: 0.5, cy: 1, angle: 0,
            stop: 0.16 transparent, stop: 0.19 #607894, stop: 0.31 #607894, stop: 0.34 transparent);
    }
    QPushButton:hover, QComboBox:hover, QLineEdit:focus { border-color: #368ceb; }
    QComboBox:focus { border-color: #619fe2; }
    QPushButton { outline: none; }
    QPushButton:checked, QPushButton:pressed { background: #e1f0ff; color: #1666bf; border-color: #88bdf7; }
    QPushButton#primary { background: #287ee0; border-color: #287ee0; color: white; font-weight: bold; }
    QPushButton#primary:hover { background: #1d6dc9; border-color: #1d6dc9; }
    QPushButton#primary:disabled { background: #edf2f8; border-color: #edf2f8; color: #7287a0; }
    QPushButton[keyboardFocus="true"]:focus {
        border: 2px solid #368ceb; padding: 0 11px; min-height: 32px;
    }
    QPushButton#primary[keyboardFocus="true"]:focus { border: 2px solid #1b3557; }
    QPushButton#link[keyboardFocus="true"]:focus, QPushButton#editCover[keyboardFocus="true"]:focus {
        border: 2px solid #368ceb; padding: 0 2px; min-height: 22px;
    }
    QComboBox:focus, QLineEdit:focus, QListWidget:focus { outline: 2px solid #368ceb; outline-offset: -2px; }
    QComboBox QAbstractItemView { background: white; selection-background-color: #e1f0ff; selection-color: #1666bf; }
    QTableWidget, QPlainTextEdit { background: palette(base); border: 1px solid #dce5f0; padding: 4px; }
    QTableWidget::item:selected, QListWidget::item:selected { background: #e1f0ff; color: #1666bf; }
    QHeaderView::section { padding: 7px; background: palette(base); color: #607894; border: none; }
    QScrollBar:vertical { width: 9px; background: transparent; }
    QScrollBar::handle:vertical { background: #cdd9e8; border-radius: 4px; min-height: 28px; }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
    QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
)qss";

QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

QLabel* Label(const QString& text, const QString& name = "caption")
{
    auto* label = new QLabel(text);
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    return label;
}

QPushButton* Button(const QString& text, const QString& name = "")
{
    auto* button = new QPushButton(text);
    button->setCursor(Qt::PointingHandCursor);
    button->setObjectName(name);
    return button;
}

} // namespace

LibraryWindow::LibraryWindow(const std::filesystem::path& directory)
    : library_(directory / "atri.db"), directory_(PathText(directory)),
      settings_(directory_ + "/desktop.ini", QSettings::IniFormat)
{
    setWindowTitle(brandName);
    setObjectName("window");
    // 添加作品等对话框在运行时创建，和主窗口共用同一套焦点提示。
    qApp->installEventFilter(this);
    setAcceptDrops(true);
    setMinimumSize(832, 536);
    resize(1160, 756);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this]
            {
                if (settings_.value("theme", 0).toInt() == 2)
                {
                    Appearance();
                }
            });
    Rebuild();
    // CLI 可以在桌面打开时隐藏作品。先关闭仍持有旧内容的对话框，再刷新列表和计数。
    auto* privacy = new QTimer(this);
    connect(privacy, &QTimer::timeout, this,
            [this]
            {
                const auto result = PrivacyGeneration(library_.File());
                const auto* revision = std::get_if<std::int64_t>(&result);
                if (!revision || *revision == privacyGeneration_)
                {
                    if ((homeButton_->isChecked() || Filtered()) && !QApplication::activeModalWidget())
                    {
                        const auto stamp = library_.ActivityStamp();
                        if (const auto* next = std::get_if<std::string>(&stamp); next && *next != homeStamp_)
                        {
                            homeStamp_ = *next;
                            Refresh();
                        }
                    }
                    return;
                }
                if (auto* dialog = QApplication::activeModalWidget())
                {
                    // 与隐私变更无关的编辑表单仍可保存，不能在用户编辑时替换其作品指针。
                    bool stale = Current() && std::holds_alternative<Error>(library_.Show(Current()->id));
                    // 模态对话框是独立窗口。跨窗口检查父链，避免关掉另一个档案的对话框。
                    auto* parent = dialog;
                    while (parent && parent != this)
                    {
                        stale |= parent->property("libraryReport").toBool();
                        parent = parent->parentWidget();
                    }
                    if (stale && dialog->isEnabled() && parent == this)
                    {
                        dialog->close();
                    }
                    return;
                }
                Refresh();
            });
    connect(privacy, &QTimer::timeout, this, &LibraryWindow::UpdateLaunch);
    privacy->start(1000);
    setProperty("startInTray", tray_.isVisible() && settings_.value("startInTray", false).toBool());
}

bool LibraryWindow::eventFilter(QObject* watched, QEvent* event)
{
    const bool focusIn = event->type() == QEvent::FocusIn;
    if (!focusIn && event->type() != QEvent::MouseButtonPress)
    {
        return false;
    }
    // 点回已有焦点的按钮或点击空白处都不会触发新的 FocusIn。
    auto* button = qobject_cast<QPushButton*>(focusIn ? watched : QApplication::focusWidget());
    if (!button)
    {
        return false;
    }
    const auto reason = focusIn ? static_cast<QFocusEvent*>(event)->reason() : Qt::MouseFocusReason;
    const bool keyboard =
        reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason || reason == Qt::ShortcutFocusReason;
    if (button->property("keyboardFocus").toBool() != keyboard)
    {
        button->setProperty("keyboardFocus", keyboard);
        button->style()->unpolish(button);
        button->style()->polish(button);
        button->update();
    }
    return false;
}

void LibraryWindow::Rebuild()
{
    if (content_)
    {
        layout()->removeWidget(content_);
        content_->hide();
        content_->deleteLater();
    }
    uiLanguage = settings_.value("language", 0).toInt();
    Appearance();
    content_ = new QWidget;
    this->layout()->addWidget(content_);
    auto* layout = new QVBoxLayout(content_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(Header());
    auto* body = new QHBoxLayout;
    body->setSpacing(0);
    browser_ = Browser();
    body->addWidget(Navigation());
    home_ = new QScrollArea;
    home_->setWidgetResizable(true);
    home_->setObjectName("home");
    body->addWidget(home_, 1);
    panes_ = new QSplitter;
    panes_->setObjectName("libraryPanes");
    panes_->setChildrenCollapsible(false);
    panes_->addWidget(browser_);
    details_ = Details();
    panes_->addWidget(details_);
    panes_->setStretchFactor(0, 1);
    body->addWidget(panes_, 1);
    connect(panes_, &QSplitter::splitterMoved, this,
            [this]
            {
                if (items_->Compact())
                {
                    settings_.setValue("split/widths", panes_->saveState());
                }
            });
    batch_ = BatchPanel();
    body->addWidget(batch_);
    layout->addLayout(body, 1);
    SetLayout(view_);
    UpdateTray();
#ifdef Q_OS_WIN
    RegisterCapture();
#endif
    Refresh();
}

QWidget* LibraryWindow::Header()
{
    auto* header = new QWidget;
    header->setObjectName("header");
    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(26, 17, 26, 17);
    row->setSpacing(12);
    auto* icon = new QLabel;
    icon->setPixmap(BrandIcon().pixmap(QSize(36, 36), devicePixelRatioF()));
    row->addWidget(icon);
    row->addWidget(Label(brandName, "brand"));
    row->addSpacing(8);
    search_ = new QLineEdit;
    search_->setPlaceholderText(Ui("搜索标题、拼音、别名或标签    Ctrl+F",
                                   "Titles, pinyin, aliases or tags    Ctrl+F",
                                   "タイトル・ピンイン・別名・タグ    Ctrl+F"));
    search_->setAcceptDrops(false);
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(400);
    search_->setAccessibleName(Ui("搜索作品", "Search games", "作品を検索"));
    row->addWidget(search_, 2);
    row->addStretch(1);
    auto* commands = Button(Ui("命令", "Commands", "コマンド"), "commands");
    // 按钮快捷键会延迟模拟点击。立即接管输入，避免紧接的回车传给游戏列表。
    auto* palette = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), header);
    palette->setAutoRepeat(false);
    connect(palette, &QShortcut::activated, commands, &QPushButton::click);
    commands->setToolTip(Ui("命令面板", "Command palette", "コマンドパレット") + QString("  ") +
                         palette->key().toString(QKeySequence::NativeText));
    row->addWidget(commands);
    connect(commands, &QPushButton::clicked, this, &LibraryWindow::ShowCommands);
    auto* reload = Button(Ui("刷新", "Refresh", "更新"));
    reload->setProperty("command", "ui.refresh");
    reload->setShortcut(QKeySequence::Refresh);
    reload->setToolTip(Ui("重新读取游戏库 (F5)", "Reload library (F5)", "再読み込み (F5)"));
    row->addWidget(reload);
    auto* scan = Button(Ui("扫描", "Scan", "スキャン"));
    scan->setProperty("command", "library.scan");
    scan->setToolTip(Ui("按目录扫描游戏库或读取 Steam 清单",
                        "Scan a game library by folder or read Steam manifests",
                        "フォルダーごとに検索、または Steam の情報を読み込みます"));
    row->addWidget(scan);
    connect(scan, &QPushButton::clicked, this,
            [this]
            {
                Scan(QString());
            });
    auto* add = Button(Ui("＋ 添加作品", "＋ Add game", "＋ 作品追加"), "primary");
    add->setProperty("command", "game.add");
    add->setShortcut(QKeySequence::New);
    row->addWidget(add);
    auto* stats = Button(Ui("统计", "Stats", "統計"));
    stats->setProperty("command", "stats.year");
    stats->setObjectName("statistics");
    row->addWidget(stats);
    connect(stats, &QPushButton::clicked, this, &LibraryWindow::ShowStatistics);
    auto* options = Button(Ui("设置", "Settings", "設定"));
    options->setProperty("command", "ui.settings");
    options->setObjectName("preferences");
    row->addWidget(options);
    connect(options, &QPushButton::clicked, this, &LibraryWindow::Preferences);
    connect(add, &QPushButton::clicked, this,
            [this]()
            {
                AddGame();
            });
    connect(reload, &QPushButton::clicked, this,
            [this]()
            {
                Refresh();
            });
    connect(new QShortcut(QKeySequence::Find, header), &QShortcut::activated, search_,
            [this]()
            {
                search_->setFocus();
                search_->selectAll();
            });
    connect(search_, &QLineEdit::returnPressed, this,
            [this]
            {
                if (items_->isVisible())
                {
                    items_->setFocus(Qt::ShortcutFocusReason);
                }
            });
    auto* back = new QShortcut(QKeySequence(Qt::Key_Escape), header);
    back->setAutoRepeat(false);
    connect(back, &QShortcut::activated, this,
            [this]
            {
                if (items_->selectedItems().size() > 1)
                {
                    items_->setCurrentRow(qMax(0, items_->currentRow()), QItemSelectionModel::ClearAndSelect);
                    items_->setFocus(Qt::ShortcutFocusReason);
                }
                else if (Filtered() || !collection_.empty() || homeButton_->isChecked())
                {
                    libraryButton_->click();
                }
                else if (items_->isVisible() && !items_->hasFocus())
                {
                    items_->setFocus(Qt::ShortcutFocusReason);
                }
                else
                {
                    homeButton_->click();
                }
            });
    connect(search_, &QLineEdit::textChanged, this,
            [this]()
            {
                if (homeButton_->isChecked())
                {
                    libraryButton_->setChecked(true);
                }
                Refresh();
            });
    return header;
}

QWidget* LibraryWindow::Browser()
{
    auto* browser = new QWidget;
    auto* layout = new QVBoxLayout(browser);
    layout->setContentsMargins(16, 20, 16, 14);
    layout->setSpacing(12);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(10, 0, 10, 0);
    row->addWidget(Label(Ui("游戏库", "Library", "ライブラリ"), "heading"));
    count_ = Label("");
    row->addWidget(count_);
    row->addStretch();
    filter_ = new QComboBox;
    filter_->setAccessibleName(Ui("游玩状态筛选", "Filter by status", "状態で絞り込み"));
    filter_->addItem(Ui("全部状态", "All statuses", "すべて"));
    AddStatuses(*filter_);

    auto* views = new QButtonGroup(browser);
    views->addButton(Button(Ui("封面", "Covers", "表紙"), "covers"));
    views->addButton(Button(Ui("列表", "List", "一覧"), "list"));
    views->addButton(Button(Ui("分栏", "Split", "分割"), "split"));
    view_ = settings_.value("view", "covers").toString();
    if (view_ != "list" && view_ != "split")
    {
        view_ = "covers";
    }
    for (auto* view : views->buttons())
    {
        view->setProperty("command", "ui." + view->objectName());
        view->setCheckable(true);
        view->setChecked(view->objectName() == view_);
        row->addWidget(view);
    }
    layout->addLayout(row);

    auto* order = new QHBoxLayout;
    order->addWidget(filter_);
    advanced_ = Button(Ui("筛选", "Filters", "絞り込み"), "advancedFilters");
    advanced_->setProperty("command", "ui.filters");
    advanced_->setCheckable(true);
    order->addWidget(advanced_);
    connect(advanced_, &QPushButton::clicked, this, &LibraryWindow::EditFilters);
    order->addStretch();
    sort_ = new QComboBox;
    sort_->setObjectName("librarySort");
    sort_->setAccessibleName(Ui("排序方式", "Sort by", "並び順"));
    sort_->addItem(Ui("标题", "Title", "タイトル"), "title");
    sort_->addItem(Ui("添加时间", "Date added", "追加日"), "created_at");
    sort_->addItem(Ui("最近游玩", "Last played", "最終プレイ"), "last_played");
    sort_->addItem(Ui("累计时长", "Play time", "プレイ時間"), "play_seconds");
    sort_->addItem(Ui("发售日期", "Release date", "発売日"), "released");
    sort_->setCurrentIndex(qMax(0, sort_->findData(settings_.value("sort"))));
    order->addWidget(sort_);
    direction_ = Button("");
    direction_->setObjectName("sortDirection");
    direction_->setCheckable(true);
    direction_->setChecked(settings_.value("descending", false).toBool());
    order->addWidget(direction_);
    const auto saveOrder = [this]
    {
        settings_.setValue(view_ + "/sort", sort_->currentData());
        settings_.setValue(view_ + "/descending", direction_->isChecked());
    };
    const auto orderChanged = [this, saveOrder]
    {
        saveOrder();
        Refresh("", true);
    };
    connect(sort_, &QComboBox::currentIndexChanged, this, orderChanged);
    connect(direction_, &QPushButton::clicked, this, orderChanged);
    manualOrder_ = Label(Ui("拖动作品排序", "Drag to reorder", "ドラッグで並べ替え"));
    order->addWidget(manualOrder_);
    layout->addLayout(order);

    auto* games = new GameList(directory_, settings_);
    items_ = games;
    layout->addWidget(games, 1);
    empty_ = new QWidget;
    auto* welcome = new QVBoxLayout(empty_);
    welcome->setSpacing(18);
    welcome->addStretch(2);
    auto* icon = new QLabel;
    icon->setPixmap(BrandIcon().pixmap(QSize(72, 72), devicePixelRatioF()));
    welcome->addWidget(icon, 0, Qt::AlignCenter);
    emptyMessage_ = Label("", "empty");
    emptyMessage_->setAlignment(Qt::AlignCenter);
    welcome->addWidget(emptyMessage_);
    emptyAction_ = Button("", "primary");
    welcome->addWidget(emptyAction_, 0, Qt::AlignCenter);
    welcome->addStretch(3);
    connect(emptyAction_, &QPushButton::clicked, this,
            [this]()
            {
                if (!Filtered())
                {
                    if (!collection_.empty())
                    {
                        libraryButton_->click();
                        return;
                    }
                    AddGame();
                }
                else
                {
                    ClearFilters();
                    Refresh();
                }
            });
    layout->addWidget(empty_, 1);
    connect(views, &QButtonGroup::buttonClicked, this,
            [this, saveOrder](QAbstractButton* button)
            {
                if (view_ == button->objectName())
                {
                    return;
                }
                // 首次切换也要记住原视图的默认排序，不能被新视图后续的修改影响。
                saveOrder();
                settings_.setValue("view", button->objectName());
                const auto oldSort = sort_->currentIndex();
                const bool descending = direction_->isChecked();
                SetLayout(button->objectName());
                saveOrder();
                if (sort_->currentIndex() != oldSort || direction_->isChecked() != descending)
                {
                    Refresh("", true);
                }
                else
                {
                    ShowDetails();
                }
                items_->setFocus();
            });
    connect(filter_, &QComboBox::currentIndexChanged, this,
            [this]()
            {
                Refresh();
            });
    connect(games, &QListWidget::itemSelectionChanged, this, &LibraryWindow::ShowDetails);
    connect(games, &QListWidget::itemActivated, this,
            [this]
            {
                if (items_->CanActivate())
                {
                    StartGame();
                }
            });
    auto* preview = new QShortcut(QKeySequence(Qt::Key_Space), games);
    preview->setContext(Qt::WidgetShortcut);
    preview->setAutoRepeat(false);
    connect(preview, &QShortcut::activated, this,
            [this]
            {
                if (items_->CanActivate())
                {
                    PreviewCover();
                }
            });
    return browser;
}

void LibraryWindow::SetLayout(const QString& view)
{
    view_ = view;
    items_->SetLayout(view);
    const QSignalBlocker block(sort_);
    sort_->setCurrentIndex(qMax(0, sort_->findData(settings_.value(view + "/sort", sort_->currentData()))));
    direction_->setChecked(settings_.value(view + "/descending", direction_->isChecked()).toBool());
    const bool split = items_->Compact();
    panes_->setHandleWidth(split ? 6 : 0);
    panes_->handle(1)->setEnabled(split);
    details_->setMaximumWidth(split ? QWIDGETSIZE_MAX : 316);
    title_->setWordWrap(split);
    subtitle_->setWordWrap(split);
    art_->setFixedSize(260, split ? 300 : 156);
    if (!split || !panes_->restoreState(settings_.value("split/widths").toByteArray()))
    {
        panes_->setSizes(QList<int>() << 520 << (split ? 460 : 316));
    }
}

QWidget* LibraryWindow::Details()
{
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFixedWidth(316);
    auto* panel = new QWidget;
    panel->setObjectName("panel");
    scroll->setWidget(panel);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(23, 22, 23, 22);
    layout->setSpacing(10);
    auto* actions = new QHBoxLayout;
    actions->addWidget(Label(Ui("作品详情", "Details", "作品情報")));
    actions->addStretch();
    auto* edit = Button(Ui("编辑", "Edit", "編集"), "link");
    auto* more = Button("•••", "link");
    more->setAccessibleName(Ui("更多作品操作", "More actions", "その他の操作"));
    actions->addWidget(edit);
    auto* cover = Button(Ui("封面…", "Cover…", "表紙…"), "editCover");
    cover->setAccessibleName(Ui("更换或裁剪封面", "Change or crop cover", "表紙の変更・切り抜き"));
    actions->addWidget(cover);
    connect(cover, &QPushButton::clicked, this, &LibraryWindow::ChooseCover);
    actions->addWidget(more);
    layout->addLayout(actions);
    auto* menu = new QMenu(panel);
    gameMenu_ = menu;
    menu->addAction(Ui("作品资料与来源…", "Metadata and sources…", "作品情報と取得元…"), this,
                    &LibraryWindow::EditMetadata)
        ->setObjectName("metadata.show");
    menu->addAction(Ui("重新定位所选程序…", "Locate program…", "プログラムの再指定…"), this,
                    &LibraryWindow::RelocateProgram)
        ->setObjectName("game.relocate");
    menu->addAction(Ui("解绑所选程序…", "Unlink program…", "プログラムの登録解除…"), this,
                    &LibraryWindow::UnlinkProgram)
        ->setObjectName("game.unlink");
    menu->addAction(Ui("预览封面", "Preview cover", "表紙のプレビュー"), this, &LibraryWindow::PreviewCover)
        ->setObjectName("ui.preview");
    menu->addAction(Ui("更换或裁剪封面…", "Change or crop cover…", "表紙の変更・切り抜き…"), this,
                    &LibraryWindow::ChooseCover)
        ->setObjectName("ui.cover");
    menu->addAction(Ui("编辑作品", "Edit game", "作品の編集"), this,
                    [this]()
                    {
                        EditGame(Action::Edit);
                    })
        ->setObjectName("game.update");
    menu->addAction(Ui("关联程序", "Link program", "プログラムの登録"), this,
                    [this]()
                    {
                        EditGame(Action::Install);
                    })
        ->setObjectName("game.install");
    menu->addSeparator();
    menu->addAction(Ui("隐藏作品…", "Hide game…", "作品を非表示…"), this, &LibraryWindow::HideGame);
    menu->addAction(Ui("移出游戏库…", "Remove from library…", "ライブラリから外す…"), this,
                    &LibraryWindow::RemoveGame)
        ->setObjectName("game.remove");
    connect(edit, &QPushButton::clicked, this,
            [this]()
            {
                EditGame(Action::Edit);
            });
    connect(more, &QPushButton::clicked, menu,
            [menu, more]()
            {
                menu->popup(more->mapToGlobal(more->rect().bottomLeft()));
            });
    items_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(items_, &QListWidget::customContextMenuRequested, menu,
            [this, menu](const QPoint& pos)
            {
                if (items_->selectedItems().size() > 1)
                {
                    return;
                }
                if (auto* item = items_->itemAt(pos))
                {
                    items_->setCurrentItem(item);
                    menu->popup(items_->viewport()->mapToGlobal(pos));
                }
            });
    art_ = new QLabel;
    art_->setFixedSize(260, 156);
    layout->addWidget(art_, 0, Qt::AlignHCenter);
    title_ = Label("", "title");
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(title_);
    subtitle_ = Label("");
    subtitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(subtitle_);
    relatedPanel_ = new QWidget(panel);
    relatedLayout_ = new QVBoxLayout(relatedPanel_);
    relatedLayout_->setContentsMargins(0, 0, 0, 0);
    relatedLayout_->setSpacing(2);
    relatedLayout_->addWidget(Label(Ui("关联作品 · 点击填入搜索", "Related games · Click to fill search",
                                       "関連作品 · クリックして検索欄へ"),
                                    "caption"));
    relatedPanel_->hide();
    layout->addWidget(relatedPanel_);
    status_ = Label("");
    auto* summary = new QHBoxLayout;
    summary->addWidget(status_);
    summary->addStretch();
    auto* metadata = Button(Ui("资料与来源", "Metadata", "作品情報"), "link");
    summary->addWidget(metadata);
    layout->addLayout(summary);
    connect(metadata, &QPushButton::clicked, this, &LibraryWindow::EditMetadata);
    auto* organize = new QHBoxLayout;
    favorite_ = Button("", "link");
    auto* membership = Button(Ui("分类…", "Collections…", "分類…"), "link");
    organize->addWidget(favorite_);
    organize->addStretch();
    organize->addWidget(membership);
    connect(favorite_, &QPushButton::clicked, this,
            [this]
            {
                if (Current() && !collections_.empty())
                {
                    SetMember("favorites", !collections_.front().Contains(Current()->id));
                }
            });
    connect(membership, &QPushButton::clicked, this, &LibraryWindow::Membership);
    layout->addLayout(organize);
    review_ = Button("", "link");
    review_->setProperty("command", "review.show");
    personal_ = Label("");
    personal_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(review_, 0, Qt::AlignLeft);
    layout->addWidget(personal_);
    connect(review_, &QPushButton::clicked, this, &LibraryWindow::EditReview);
    layout->addSpacing(4);
    auto* plans = new QHBoxLayout;
    plans->addWidget(Label(Ui("启动方案", "Launch", "起動設定")));
    plans->addStretch();
    auto* install = Button(Ui("＋ 关联程序", "＋ Link program", "＋ プログラム登録"), "link");
    plans->addWidget(install);
    layout->addLayout(plans);
    connect(install, &QPushButton::clicked, this,
            [this]()
            {
                EditGame(Action::Install);
            });
    programs_ = new QComboBox;
    programs_->setObjectName("installations");
    programs_->setAccessibleName(
        Ui("版本与本机安装实例", "Edition and local installation", "バージョンとインストール先"));
    programs_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(programs_);
#ifdef Q_OS_WIN
    auto* presetRow = new QHBoxLayout;
    launchPresets_ = new QComboBox;
    launchPresets_->setObjectName("launchPresets");
    launchPresets_->setAccessibleName(Ui("启动方案", "Launch preset", "起動設定"));
    launchPresets_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    reviewPreset_ = Button(Ui("审阅", "Review", "確認"), "link");
    reviewPreset_->setObjectName("reviewLaunchPreset");
    presetRow->addWidget(launchPresets_, 1);
    presetRow->addWidget(reviewPreset_);
    layout->addLayout(presetRow);
    connect(reviewPreset_, &QPushButton::clicked, this,
            [this]
            {
                ReviewPreset(false);
            });
#endif
    path_ = Label("");
    path_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(path_);
    launch_ = Button(Ui("启动游戏", "Play", "ゲームを起動"), "primary");
    launch_->setProperty("command", "game.launch");
    launch_->setFixedHeight(42);
    layout->addWidget(launch_);
    connect(launch_, &QPushButton::clicked, this, &LibraryWindow::StartGame);
    auto* history = new QHBoxLayout;
    auto* sessions = Button(Ui("游玩记录与计时", "Play history", "プレイ履歴"), "link");
    auto* saves = Button(Ui("存档与快照", "Saves", "セーブ"), "link");
    sessions->setProperty("command", "session.list");
    history->addWidget(sessions);
    saves->setProperty("command", "save.list");
    history->addWidget(saves);
    layout->addLayout(history);
    auto* journal = new QHBoxLayout;
    auto* routes = Button(Ui("路线与笔记", "Routes and notes", "ルート・メモ"), "link");
    auto* gallery = Button(Ui("截图", "Screenshots", "スクリーンショット"), "link");
    routes->setProperty("command", "route.list");
    journal->addWidget(routes);
    gallery->setProperty("command", "screenshot.list");
    journal->addWidget(gallery);
    layout->addLayout(journal);
    connect(routes, &QPushButton::clicked, this, &LibraryWindow::ShowJournal);
    connect(gallery, &QPushButton::clicked, this, &LibraryWindow::ShowGallery);
    connect(sessions, &QPushButton::clicked, this, &LibraryWindow::ShowSessions);
    connect(saves, &QPushButton::clicked, this, &LibraryWindow::ShowSaves);
    layout->addSpacing(12);
    added_ = Label("");
    layout->addWidget(added_);
    identity_ = Label("", "small");
    identity_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    identity_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(identity_);
    layout->addStretch();
    connect(programs_, &QComboBox::currentIndexChanged, this,
            [this](int index)
            {
                if (index >= 0 && Current())
                {
                    const auto role = programs_->currentData().isValid() ? Qt::UserRole : editionRole;
                    RememberProgram(Current()->id, programs_->currentData(role).toString().toStdString());
                }
                ShowProgram();
            });
    return scroll;
}

const Game* LibraryWindow::Current() const
{
    return items_->Current();
}

void LibraryWindow::ClearFilters()
{
    const QSignalBlocker blockSearch(search_);
    const QSignalBlocker blockFilter(filter_);
    search_->clear();
    filter_->setCurrentIndex(0);
    conditions_.clear();
    ruleId_.clear();
    criteria_ = LibraryFilter();
    developer_.clear();
}

bool LibraryWindow::Filtered() const
{
    return !search_->text().isEmpty() || filter_->currentIndex() != 0 || !developer_.empty() ||
           criteria_ != LibraryFilter() || !ruleId_.isEmpty();
}

void LibraryWindow::Refresh(const std::string& selectId, bool preserveSelection)
{
    const auto visibility = PrivacyGeneration(library_.File());
    if (const auto* revision = std::get_if<std::int64_t>(&visibility))
    {
        if (privacyGeneration_ != *revision)
        {
            if (auto* menu = tray_.contextMenu())
            {
                menu->close();
                if (auto* resume = menu->findChild<QAction*>("trayResume"))
                {
                    resume->setData(QVariant());
                    resume->setEnabled(false);
                }
            }
            if (ruleId_.isEmpty())
            {
                ClearFilters();
            }
            QPixmapCache::clear();
        }
        privacyGeneration_ = *revision;
    }
    if (!selectId.empty() && homeButton_->isChecked())
    {
        collection_.clear();
        libraryButton_->setChecked(true);
    }
    UpdateRules();
    UpdateCollections();
    advanced_->setChecked(Filtered());
    const bool home = homeButton_->isChecked();
    home_->setVisible(home);
    panes_->setVisible(!home);
    if (auto* page = home_->takeWidget())
    {
        page->hide();
        page->deleteLater();
    }
    if (home)
    {
        items_->SetGames(Games(), "");
        ShowDetails();
        ShowHome();
        return;
    }
    const auto id = selectId.empty() && Current() ? Current()->id : selectId;
    direction_->setText(direction_->isChecked() ? Ui("↓ 降序", "↓ Desc", "↓ 降順")
                                                : Ui("↑ 升序", "↑ Asc", "↑ 昇順"));
    LibraryView view;
    view.developer = developer_;
    view.filter = criteria_;
    view.sort = (direction_->isChecked() ? "-" : "") + sort_->currentData().toString().toStdString();
    if (!collection_.empty())
    {
        view.sort = "title";
    }
    auto result =
        library_.List(search_->text().toStdString(), filter_->currentData().toString().toStdString(),
                      settings_.value("primary").toString().toStdString(),
                      settings_.value("secondary").toString().toStdString(), view);
    if (const auto* error = std::get_if<Error>(&result))
    {
        // 刷新失败后不能继续操作上一次读到的安装实例。
        items_->SetGames(Games(), "");
        ShowDetails();
        items_->hide();
        count_->clear();
        empty_->show();
        emptyMessage_->setText(Ui("无法读取游戏库，请检查档案后刷新",
                                  "Cannot read the library. Check the profile and refresh.",
                                  "ライブラリを読み込めません。プロファイルを確認してください。"));
        emptyAction_->hide();
        Report(*error);
        return;
    }
    auto games = std::get<Games>(std::move(result));
    if (const auto* folder = SelectedCollection())
    {
        games = folder->Select(std::move(games), !search_->text().isEmpty());
    }
    items_->SetGames(std::move(games), id, preserveSelection);
    count_->setText(QString(Ui("%1 部作品", "%1 games", "%1 作品")).arg(items_->count()));
    items_->setVisible(items_->count() > 0);
    empty_->setVisible(items_->count() == 0);
    const bool filtered = Filtered();
    emptyMessage_->setText(
        filtered ? Ui("没有符合条件的作品", "No matches", "該当する作品がありません")
                 : Ui("拖入游戏文件夹、程序或快捷方式，自动识别第一部作品",
                      "Drop a folder, program or shortcut to identify your first game.",
                      "ゲームフォルダー、プログラム、ショートカットをドロップして作品を検出します。"));
    emptyAction_->setText(filtered ? Ui("清除筛选", "Clear filters", "絞り込みを解除")
                                   : Ui("添加第一部作品", "Add your first game", "最初の作品を追加"));
    if (!filtered && !collection_.empty())
    {
        emptyMessage_->setText(Ui("暂无作品，在全部作品中选择收藏或分类",
                                  "No games yet. Add games from All games.",
                                  "すべての作品から追加してください"));
        emptyAction_->setText(libraryButton_->text());
    }
    emptyAction_->show();
    ShowDetails();
}

void LibraryWindow::ShowDetails()
{
    const auto* game = Current();
    const auto selected = items_->selectedItems().size();
    batch_->setVisible(selected > 1);
    if (selected > 1)
    {
        selection_->setText(QString(Ui("已选 %1 / %2 部作品", "%1 of %2 selected", "%2 件中 %1 件を選択"))
                                .arg(selected)
                                .arg(items_->count()));
    }
    details_->setVisible(game != nullptr);
    relatedPanel_->setVisible(false);
    for (int index = relatedLayout_->count() - 1; index > 0; --index)
    {
        auto* item = relatedLayout_->takeAt(index);
        delete item->widget();
        delete item;
    }
    personal_->clear();
    personal_->hide();
    review_->setText(Ui("个人评价与笔记…", "My review and notes…", "個人評価とメモ…"));
    if (!game)
    {
        title_->clear();
        title_->setToolTip(QString());
        subtitle_->clear();
        subtitle_->setToolTip(QString());
        art_->clear();
        programs_->clear();
        path_->clear();
        identity_->clear();
        identity_->setToolTip(QString());
        return;
    }
    const bool saved = !collections_.empty() && collections_.front().Contains(game->id);
    favorite_->setText(saved ? Ui("★ 已收藏", "★ Saved", "★ お気に入り済")
                             : Ui("☆ 收藏", "☆ Favorite", "☆ お気に入り"));
    const auto title = Text(game->display_title.empty() ? game->title : game->display_title);
    const auto subtitle = Text(game->subtitle);
    subtitle_->setVisible(!subtitle.isEmpty());
    subtitle_->setToolTip(Qt::convertFromPlainText(subtitle));
    subtitle_->setText(
        items_->Compact() ? subtitle : subtitle_->fontMetrics().elidedText(subtitle, Qt::ElideRight, 256));
    const auto metadata = library_.GetMetadata(game->id);
    if (const auto* info = std::get_if<Metadata>(&metadata))
    {
        const auto related = info->fields.find("related");
        if (related != info->fields.end())
        {
            QStringList seen;
            for (const auto& value : Text(related->second.value).split('\n', Qt::SkipEmptyParts))
            {
                const auto relatedTitle = value.trimmed();
                if (relatedTitle.isEmpty() || seen.contains(relatedTitle))
                {
                    continue;
                }
                seen << relatedTitle;
                auto* search = new QPushButton(relatedTitle, relatedPanel_);
                search->setObjectName("link");
                search->setProperty("relatedSearch", true);
                search->setToolTip(Ui("打开资料搜索并预填此标题", "Open metadata search with this title",
                                      "タイトルを入力した資料検索を開く"));
                search->setStyleSheet("text-align: left;");
                relatedLayout_->addWidget(search);
                connect(search, &QPushButton::clicked, this,
                        [this, relatedTitle, source = Text(related->second.source)]
                        {
                            SearchRelated(relatedTitle, source);
                        });
            }
            relatedPanel_->setVisible(!seen.isEmpty());
        }
    }
    title_->setToolTip(Qt::convertFromPlainText(title));
    title_->setText(items_->Compact() ? title : title_->fontMetrics().elidedText(title, Qt::ElideRight, 256));
    const auto& status = StatusFor(Text(game->status));
    status_->setText(QString("●  ") + status.name);
    status_->setStyleSheet(
        QString("color: %1;")
            .arg(
                QColor(status.color).lighter(palette().base().color().lightness() < 128 ? 155 : 100).name()));
    const auto date = QDateTime::fromString(Text(game->created_at), Qt::ISODateWithMs).toLocalTime();
    added_->setText(Ui("添加于  ", "Added  ", "追加日  ") + date.toString("yyyy-MM-dd"));
    QPixmap banner(art_->size() * devicePixelRatioF());
    banner.setDevicePixelRatio(devicePixelRatioF());
    banner.fill(Qt::transparent);
    QPainter painter(&banner);
    painter.setRenderHint(QPainter::Antialiasing);
    QPixmap backdrop;
    const Journal journal(library_.File());
    const auto personal = journal.Personal(game->id);
    if (const auto* record = std::get_if<Journal::Json>(&personal))
    {
        const auto rating = record->at("rating").get<int>();
        review_->setText(review_->text() + "   " +
                         (rating ? QString("%1 / 10").arg(rating) : Ui("未评分", "Unrated", "未評価")));
        QStringList lines;
        for (const auto& tag : record->at("tags"))
        {
            lines << "#" + Text(tag.get<std::string>());
        }
        if (record->at("note") != "")
        {
            lines << Text(record->at("note").get<std::string>()).simplified();
        }
        personal_->setText(personal_->fontMetrics().elidedText(lines.join("   "), Qt::ElideRight, 256));
        personal_->setVisible(!lines.isEmpty());
    }
    const auto gallery = journal.Gallery(game->id);
    if (const auto* result = std::get_if<Journal::Json>(&gallery))
    {
        for (const auto& shot : result->at("items"))
        {
            if (shot.value("background", false))
            {
                try
                {
                    backdrop.load(PathText(journal.Picture(shot.at("id"))));
                }
                catch (const Error&)
                {
                    // 不可信路径使用封面回退。
                }
                catch (const std::filesystem::filesystem_error&)
                {
                }
                break;
            }
        }
    }
    PaintCover(painter, art_->rect(), backdrop.isNull() ? Cover(directory_, Text(game->id)) : backdrop,
               !backdrop.isNull());
    painter.end();
    art_->setPixmap(banner);
    if (isVisible() && settings_.value("animation", true).toBool() &&
        !settings_.value("performance", false).toBool())
    {
        auto* fade = new QGraphicsOpacityEffect(art_);
        art_->setGraphicsEffect(fade);
        auto* transition = new QPropertyAnimation(fade, "opacity", fade);
        transition->setDuration(150);
        transition->setStartValue(0.35);
        transition->setEndValue(1.0);
        transition->start(QAbstractAnimation::DeleteWhenStopped);
    }

    {
        const QSignalBlocker block(programs_);
        programs_->clear();
        programs_->setPlaceholderText(Ui("请选择版本与安装实例", "Choose an edition or installation",
                                         "バージョンとインストール先を選択"));
        const auto previous = settings_.value("installation/" + Text(game->id)).toString();
        int programIndex = -1;
        for (const auto& edition : game->editions)
        {
            const auto editionId = Text(edition.id);
            if (edition.installations.empty())
            {
                programs_->addItem(Text(edition.name) +
                                   Ui("  ·  未安装", "  ·  Not installed", "  ·  未インストール"));
                programs_->setItemData(programs_->count() - 1, editionId, editionRole);
                if (previous == editionId)
                {
                    programIndex = programs_->count() - 1;
                }
            }
            for (const auto& installation : edition.installations)
            {
                const auto path = Text(installation.executable);
                const auto mode = installation.steam_app_id.empty()
                                      ? QString()
                                      : "Steam " + Text(installation.steam_app_id) + "  ·  ";
                programs_->addItem(mode + Text(edition.name) + "  ·  " + QFileInfo(path).fileName(),
                                   Text(installation.id));
                programs_->setItemData(programs_->count() - 1, path, Qt::ToolTipRole);
                programs_->setItemData(programs_->count() - 1, editionId, editionRole);
                if (previous == Text(installation.id))
                {
                    programIndex = programs_->count() - 1;
                }
            }
        }
        // 列表顺序和程序名都可能重复或改变，只按档案中的稳定 ID 恢复选择。
        programs_->setCurrentIndex(programs_->count() == 1 ? 0 : programIndex);
    }
    ShowProgram();
}

void LibraryWindow::RememberProgram(const std::string& game, const std::string& selection)
{
    settings_.setValue("installation/" + Text(game), Text(selection));
}

void LibraryWindow::ShowProgram()
{
    const auto path = programs_->currentData(Qt::ToolTipRole).toString();
    path_->setToolTip(Qt::convertFromPlainText(path));
    path_->setText(path_->fontMetrics().elidedText(path, Qt::ElideMiddle, 256));
    path_->setVisible(!path.isEmpty());
    programs_->setEnabled(programs_->count() > 1);
    const auto installation = programs_->currentData().toString().toStdString();
    for (auto* action : gameMenu_->actions())
    {
        if (action->objectName() == "game.relocate" || action->objectName() == "game.unlink")
        {
            action->setEnabled(!installation.empty());
        }
    }
    if (const auto* game = Current())
    {
        QString ids = Ui("作品 ID", "Game ID", "作品 ID") + QString("  ") + Text(game->id);
        if (programs_->currentIndex() >= 0)
        {
            ids += QString("\n") + Ui("版本 ID", "Edition ID", "バージョン ID") + "  " +
                   programs_->currentData(editionRole).toString();
        }
        if (!installation.empty())
        {
            ids += QString("\n") + Ui("安装 ID", "Installation ID", "インストール ID") + "  " +
                   Text(installation);
        }
        identity_->setText(ids);
        identity_->setToolTip(ids);
    }
#ifdef Q_OS_WIN
    launchPresets_->clear();
    launchPresets_->setEnabled(!installation.empty());
    reviewPreset_->setEnabled(!installation.empty());
    if (!installation.empty())
    {
        const LaunchPresets presets(library_, installation);
        const auto result = presets.List();
        if (const auto* error = std::get_if<Error>(&result))
        {
            launchPresets_->addItem(Text(error->code));
            launchPresets_->setEnabled(false);
            reviewPreset_->setEnabled(false);
        }
        else
        {
            const auto& info = std::get<LaunchPresets::Json>(result);
            const auto defaultPreset = info.at("default_preset").get<std::string>();
            const auto lastPreset = info.at("last_preset").get<std::string>();
            QString direct = Ui("直接启动", "Direct", "直接起動");
            if (defaultPreset == "direct")
            {
                direct += Ui(" · 默认", " · Default", " · 既定");
            }
            if (lastPreset == "direct")
            {
                direct += Ui(" · 最近", " · Recent", " · 最近");
            }
            launchPresets_->addItem(direct, "direct");
            for (const auto& preset : info.at("presets"))
            {
                const auto id = preset.at("id").get<std::string>();
                auto name = Text(preset.at("name").get<std::string>());
                if (id == defaultPreset)
                {
                    name += Ui(" · 默认", " · Default", " · 既定");
                }
                if (id == lastPreset)
                {
                    name += Ui(" · 最近", " · Recent", " · 最近");
                }
                launchPresets_->addItem(name, Text(id));
            }
            const auto selected = lastPreset.empty() ? defaultPreset : lastPreset;
            launchPresets_->setCurrentIndex(qMax(0, launchPresets_->findData(Text(selected))));
        }
    }
#endif
    UpdateLaunch();
}

void LibraryWindow::PreviewCover()
{
    const auto* game = Current();
    if (!game)
    {
        return;
    }
    if (std::holds_alternative<Error>(library_.Show(game->id, game->revision)))
    {
        Refresh();
        return;
    }
    QDialog preview(this);
    preview.setWindowTitle(Text(game->title));
    preview.setObjectName("coverPreview");
    auto* layout = new QVBoxLayout(&preview);
    auto* image = new QLabel;
    const auto cover = Cover(directory_, Text(game->id));
    image->setPixmap(cover.scaled(size() * 0.8, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    layout->addWidget(image);
    auto* name = Label(Text(game->title));
    name->setWordWrap(true);
    name->setMaximumWidth(qMax(300, image->pixmap().width()));
    name->setAlignment(Qt::AlignCenter);
    layout->addWidget(name, 0, Qt::AlignHCenter);
    preview.exec();
}

void LibraryWindow::Report(const Error& error)
{
    QMessageBox::warning(this, Text(error.code), Text(error.message));
}

#ifdef Q_OS_WIN
bool LibraryWindow::ReviewPreset(bool launch, LaunchRequest* request)
{
    const auto* game = Current();
    const auto installation = programs_->currentData().toString().toStdString();
    const auto id = launchPresets_->currentData().toString().toStdString();
    if (!game || installation.empty() || id.empty())
    {
        return false;
    }
    const LaunchPresets presets(library_, installation);
    const auto result = presets.Show(id);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
        return false;
    }
    const auto& profile = std::get<LaunchPresets::Json>(result);
    if (profile.contains("error"))
    {
        Report(Error(3, profile.at("error").get<std::string>(), profile.at("message").get<std::string>()));
        return false;
    }
    const auto details = Text(profile.dump(2));
    if (profile.at("trusted").get<bool>())
    {
        if (!launch)
        {
            QMessageBox dialog(QMessageBox::Information,
                               Ui("启动方案审阅", "Launch preset review", "起動設定の確認"),
                               Ui("此方案已由本机用户信任。", "This preset is trusted by the local user.",
                                  "この設定はローカルユーザーが信頼済みです。"),
                               QMessageBox::Close, this);
            dialog.setDetailedText(details);
            dialog.exec();
            return false;
        }
        if (request)
        {
            request->installation_id = installation;
            request->expected_revision = game->revision;
            request->confirmed = true;
            request->preset_id = profile.at("id").get<std::string>();
            request->preset_review = profile.at("review").get<std::string>();
        }
        return true;
    }

    QMessageBox dialog(QMessageBox::Warning,
                       Ui("审阅并信任启动方案", "Review and trust launch preset", "起動設定を確認して信頼"),
                       Ui("方案中的程序和动作会在本机运行。请先检查下面的内容。",
                          "Programs and actions in this preset will run locally. Review the details first.",
                          "設定内のプログラムと動作は本機で実行されます。内容を確認してください。"),
                       QMessageBox::NoButton, this);
    dialog.setObjectName("presetTrustReview");
    dialog.setInformativeText(Ui("环境变量会保存在本机档案并传给启动进程，请勿填写密码或令牌。",
                                 "Environment values are stored in this local profile and passed to launched "
                                 "processes. Avoid passwords and tokens.",
                                 "環境変数は本機のプロファイルに保存され、起動プロセスへ渡されます。パスワー"
                                 "ドやトークンは入力しないでください。"));
    dialog.setDetailedText(details);
    auto* trust = dialog.addButton(launch ? Ui("信任并启动", "Trust and launch", "信頼して起動")
                                          : Ui("信任方案", "Trust preset", "設定を信頼"),
                                   QMessageBox::AcceptRole);
    dialog.addButton(QMessageBox::Cancel);
    dialog.exec();
    if (dialog.clickedButton() != trust)
    {
        return false;
    }
    const auto changed =
        presets.Change(PresetChange::Trust, id, game->revision, profile.at("review").get<std::string>());
    if (const auto* error = std::get_if<Error>(&changed))
    {
        Report(*error);
        return false;
    }
    const auto revision = std::get<LaunchPresets::Json>(changed).at("revision").get<std::int64_t>();
    if (request)
    {
        request->installation_id = installation;
        request->expected_revision = revision;
        request->confirmed = true;
        request->preset_id = profile.at("id").get<std::string>();
        request->preset_review = profile.at("review").get<std::string>();
    }
    else
    {
        Refresh(game->id, true);
    }
    return launch;
}
#endif

void LibraryWindow::UpdateLaunch()
{
    const auto id = programs_->currentData().toString().toStdString();
    state_ = RunState::Idle;
    if (launching_.contains(id))
    {
        state_ = RunState::Starting;
    }
    else if (!id.empty())
    {
        const auto result = GameState(library_, id);
        if (const auto* state = std::get_if<RunState>(&result))
        {
            state_ = *state;
        }
    }
    launch_->setEnabled(!id.empty() && state_ != RunState::Starting);
#ifdef Q_OS_WIN
    launch_->setText(state_ == RunState::Running
                         ? Ui("运行中 · 切回游戏", "Running · Switch to game", "実行中 · ゲームに戻る")
                     : state_ == RunState::Starting ? Ui("正在启动…", "Starting…", "起動中…")
                                                    : Ui("启动游戏", "Play", "ゲームを起動"));
#else
    launch_->setText(state_ == RunState::Running    ? Ui("运行中", "Running", "実行中")
                     : state_ == RunState::Starting ? Ui("正在启动…", "Starting…", "起動中…")
                                                    : Ui("启动游戏", "Play", "ゲームを起動"));
#endif
}

void LibraryWindow::StartGame()
{
    const auto* game = Current();
    if (!game || !launch_->isEnabled())
    {
        return;
    }
    const auto id = programs_->currentData().toString().toStdString();
    const auto gameId = game->id;
    LaunchRequest request;
#ifdef Q_OS_WIN
    if (!ReviewPreset(true, &request))
    {
        return;
    }
    // 切换时重新核对进程。刚好退出时不能把切换操作变成一次启动。
    const auto live = GameState(library_, id, true);
#else
    LaunchRequest preview;
    preview.preview = true;
    preview.installation_id = id;
    preview.expected_revision = game->revision;
    const auto checked = Launch(library_, game->id, preview);
    if (const auto* error = std::get_if<Error>(&checked))
    {
        Report(*error);
        return;
    }
    const auto& plan = std::get<LaunchInfo>(checked);
    const auto details = Ui("程序：", "Program: ", "プログラム: ") + Text(plan.installation.executable) +
                         "\n" + Ui("工作目录：", "Working directory: ", "作業ディレクトリ: ") +
                         Text(plan.working_directory);
    if (QMessageBox::question(this, Ui("确认启动", "Confirm launch", "起動の確認"), details,
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
    {
        return;
    }
    request.installation_id = plan.installation.id;
    request.expected_revision = plan.revision;
    request.confirmed = true;
    request.preset_id = plan.preset_id;
    request.preset_review = plan.preset_review;
    const auto live = GameState(library_, id);
#endif
    if (const auto* error = std::get_if<Error>(&live))
    {
        Report(*error);
        Refresh();
        return;
    }
    if (state_ == RunState::Running || std::get<RunState>(live) != RunState::Idle)
    {
        UpdateLaunch();
        return;
    }
    launching_.insert(id);
    UpdateLaunch();
#ifdef Q_OS_WIN
    if (!ChooseProgress(*this, library_.File(), id))
    {
        launching_.erase(id);
        UpdateLaunch();
        return;
    }
#endif
    RunAsync(
        *this,
        [library = library_, gameId, request]
        {
            return Launch(library, gameId, request);
        },
        [this, id](const Result<LaunchInfo>& result)
        {
            launching_.erase(id);
            UpdateLaunch();
            if (const auto* error = std::get_if<Error>(&result))
            {
                Report(*error);
                Refresh();
                return;
            }
            const auto& launched = std::get<LaunchInfo>(result);
            if (launched.monitoring)
            {
#ifdef Q_OS_WIN
                AfterLaunch(launched.game_id);
#endif
            }
            else
            {
#ifdef Q_OS_WIN
                QMessageBox::warning(this, Ui("计时不可用", "Tracking unavailable", "計測不可"),
                                     Ui("已发送启动请求，但后台不可用。请检查同目录的 atriboxd.exe。",
                                        "Launch requested. Check that atriboxd.exe is installed.",
                                        "起動要求を送信しました。atriboxd.exe を確認してください。"));
#else
                QMessageBox::information(
                    this, Ui("游戏已启动", "Game started", "ゲームを起動しました"),
                    Ui("游戏已启动。当前平台尚未提供自动计时。",
                       "The game started. Automatic playtime tracking is not available on this platform yet.",
                       "ゲームを起動しました。このプラットフォームでは自動計測をまだ利用できません。"));
#endif
            }
        });
}

void LibraryWindow::Appearance()
{
    const auto theme = settings_.value("theme", 0).toInt();
    auto* hints = qApp->styleHints();
    if (theme == 2)
    {
        hints->unsetColorScheme();
    }
    else
    {
        hints->setColorScheme(theme == 1 ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    }
    const bool dark = theme == 1 || (theme == 2 && hints->colorScheme() == Qt::ColorScheme::Dark);
    QString style = libraryStyle;
    auto palette = qApp->style()->standardPalette();
    const QColor text(dark ? "#e1ebfa" : "#203652");
    const QColor base(dark ? "#19212f" : "#ffffff");
    palette.setColor(QPalette::Window, dark ? QColor("#10141c") : QColor("#f5f8fc"));
    palette.setColor(QPalette::Base, base);
    palette.setColor(QPalette::Button, base);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::PlaceholderText, dark ? QColor("#a6b9d1") : QColor("#607894"));
    palette.setColor(QPalette::Highlight, dark ? QColor("#274870") : QColor("#368ceb"));
    palette.setColor(QPalette::HighlightedText, Qt::white);
    qApp->setPalette(palette);
    if (dark)
    {
        style.replace("background: white", "background: #19212f");
        style.replace("#f5f8fc", "#10141c")
            .replace("#203652", "#e1ebfa")
            .replace("#1b3557", "#ecf4ff")
            .replace("#607894", "#a6b9d1")
            .replace("#5a7697", "#b5c7df")
            .replace("#368ceb", "#69b5ff")
            .replace("#1e6cc4", "#69b5ff")
            .replace("#1666bf", "#b5dcff")
            .replace("#e0e9f3", "#2b394e")
            .replace("#dce5f0", "#394a63")
            .replace("#e6f2ff", "#274870")
            .replace("#ebf4ff", "#253752")
            .replace("#e1f0ff", "#274870")
            .replace("#edf2f8", "#222e40")
            .replace("#cdd9e8", "#415575");
    }
    setStyleSheet(style);
    QPixmapCache::setCacheLimit((settings_.value("performance", false).toBool() ? 12 : 48) * 1024);
}
