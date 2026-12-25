#include "library_window.hpp"

#include "application/batch_metadata.hpp"
#include "application/journal.hpp"
#include "application/presets.hpp"
#include "application/privacy.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "game_list.hpp"
#include "history.hpp"
#include "subject.hpp"
#include "sync.hpp"
#include "theme.hpp"
#include "ui.hpp"
#include <QApplication>
#include <QPixmapCache>
#include <QStyle>
#include <QStyleHints>
#include <QTimer>
#include <QVariantAnimation>

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QFileInfo>
#include <QFocusEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QTextDocument>
#include <QVBoxLayout>

namespace
{
using namespace atri;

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

// 按钮只是操作的一个入口，收起详情时菜单和命令面板仍使用同一份状态。
QPushButton* ActionButton(QAction* action)
{
    auto* button = Button(action->text(), "link");
    const auto update = [action, button]
    {
        button->setEnabled(action->isEnabled());
        button->setText(action->text());
    };
    QObject::connect(action, &QAction::changed, button, update);
    QObject::connect(button, &QPushButton::clicked, action, &QAction::trigger);
    update();
    return button;
}

// 分栏宽度也会随拖动改变。按当前字体和译文的实际宽度换行，保留每组控件的键盘顺序。
class ToolRow : public QWidget
{
  public:
    ToolRow() : row_(this)
    {
        row_.setContentsMargins(0, 0, 0, 0);
        row_.addLayout(first, 1);
        row_.addLayout(second);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    QSize minimumSizeHint() const override
    {
        return QSize(qMax(first->minimumSize().width(), second->minimumSize().width()), sizeHint().height());
    }

    QHBoxLayout* first = new QHBoxLayout;
    QHBoxLayout* second = new QHBoxLayout;

  protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
        {
            const int required = first->sizeHint().width() + second->sizeHint().width() + row_.spacing();
            row_.setDirection(width() < required ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        }
        return QWidget::event(event);
    }

  private:
    QHBoxLayout row_;
};

} // namespace

// 滚动时只移动详情面板。淡入直接画在封面自身的坐标系里，避免图形效果缓存旧的视口位置。
class LibraryWindow::DetailCover final : public QWidget
{
  public:
    DetailCover()
    {
        fade_.setDuration(150);
        fade_.setStartValue(0.35);
        fade_.setEndValue(1.0);
        connect(&fade_, &QVariantAnimation::valueChanged, this, qOverload<>(&QWidget::update));
    }

    void SetImage(const QPixmap& image, bool animate = false)
    {
        fade_.stop();
        image_ = image;
        if (animate)
        {
            fade_.start();
        }
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        if (fade_.state() == QAbstractAnimation::Running)
        {
            painter.setOpacity(fade_.currentValue().toReal());
        }
        painter.drawPixmap(0, 0, image_);
    }

  private:
    QPixmap image_;
    QVariantAnimation fade_;
};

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
    // 可用区域已扣除任务栏，还要给窗口边框和标题栏留出空间。
    resize(QSize(1280, 800).boundedTo(screen()->availableGeometry().size() - QSize(32, 64)));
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
    connect(privacy, &QTimer::timeout, this,
            [this]
            {
                if (metadataChanged_ && !QApplication::activeModalWidget())
                {
                    // 合并短时间内的更新，避免在编辑对话框仍持有作品指针时重建列表。
                    metadataChanged_ = false;
                    Refresh("", true);
                }
                if (!fillingMetadata_)
                {
                    metadataTickets_ = PendingMetadata(library_);
                    if (!metadataTickets_.empty())
                    {
                        metadataErrors_.clear();
                        FillReceivedWorks();
                    }
                }
            });
    privacy->start(1000);
    setProperty("startInTray", tray_.isVisible() && settings_.value("startInTray", false).toBool());
}

void LibraryWindow::FillReceivedWorks()
{
    fillingMetadata_ = !metadataTickets_.empty();
    metadataProgress_->setVisible(fillingMetadata_ || !metadataErrors_.empty());
    metadataProgress_->setToolTip(metadataErrors_.join("\n"));
    if (!fillingMetadata_)
    {
        metadataProgress_->setText(
            Ui("部分资料未补全", "Some details unavailable", "一部の資料を取得できません"));
        return;
    }
    metadataProgress_->setText(
        QString(Ui("正在补全资料 · 剩余 %1", "Fetching details · %1 left", "資料を取得中 · 残り %1 件"))
            .arg(metadataTickets_.size()));
    const auto ticket = std::move(metadataTickets_.back());
    metadataTickets_.pop_back();
    RunAsync(
        *this,
        [library = library_, ticket, language = PreferredLanguage(settings_)]
        {
            return FillSyncedMetadata(library, ticket, MetadataRequests(language), CoverPng);
        },
        [this](const Result<std::string>& result)
        {
            if (const auto* game = std::get_if<std::string>(&result))
            {
                InvalidateCover(CoverPath(directory_, Text(*game)));
            }
            else
            {
                const auto& error = std::get<Error>(result);
                const auto message = ErrorText(error) + " [" + Text(error.code) + "]";
                if (!metadataErrors_.contains(message))
                {
                    metadataErrors_ << message;
                }
            }
            // 封面失败时简介等字段可能已保存。逐部派发，退出时不等待剩余作品。
            metadataChanged_ = true;
            FillReceivedWorks();
        });
}

bool LibraryWindow::eventFilter(QObject* watched, QEvent* event)
{
    // 滚动详情时不应顺手改写作品状态。下拉列表仍可正常滚动。
    if (event->type() == QEvent::Wheel && watched == status_)
    {
        event->ignore();
        return true;
    }
    if (event->type() == QEvent::MouseButtonDblClick && watched == art_ && pageGame_.empty())
    {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        if (mouse->button() == Qt::LeftButton && mouse->modifiers() == Qt::NoModifier)
        {
            OpenGamePage();
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonPress &&
        static_cast<QMouseEvent*>(event)->button() == Qt::BackButton)
    {
        // 全局事件过滤器也会收到其他档案和弹窗的事件。
        auto* widget = qobject_cast<QWidget*>(watched);
        if (widget && widget->window() == this && !QApplication::activeModalWidget() &&
            !QApplication::activePopupWidget())
        {
            Back();
            return true;
        }
    }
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
    SetUiLanguage(settings_.value("language", 0).toInt());
    Appearance();
    content_ = new QWidget;
    this->layout()->addWidget(content_);
    auto* layout = new QVBoxLayout(content_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    page_ = Page::Library;
    pages_.clear();
    history_.clear();
    buttons_.clear();
    pageGame_.clear();
    header_ = Header();
    layout->addWidget(header_);
    auto* body = new QHBoxLayout;
    body->setSpacing(0);
    browser_ = Browser();
    body->addWidget(Navigation());
    home_ = new QScrollArea;
    home_->setWidgetResizable(true);
    home_->setObjectName("home");
    body->addWidget(home_, 1);
    home_->hide();
    extra_ = new QScrollArea;
    extra_->setWidgetResizable(true);
    extraPanel_ = new QWidget;
    auto* pages = new QVBoxLayout(extraPanel_);
    pages->setContentsMargins(0, 0, 0, 0);
    extra_->setWidget(extraPanel_);
    extra_->hide();
    body->addWidget(extra_, 1);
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

QWidget* LibraryWindow::Browser()
{
    auto* browser = new QWidget;
    auto* layout = new QVBoxLayout(browser);
    layout->setContentsMargins(16, 20, 16, 14);
    layout->setSpacing(12);
    auto* row = new ToolRow;
    row->first->addWidget(Label(Ui("游戏库", "Library", "ライブラリ"), "heading"));
    count_ = Label("");
    row->first->addWidget(count_);
    row->first->addStretch();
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
        row->second->addWidget(view);
    }
    layout->addWidget(row);

    auto* order = new ToolRow;
    order->first->addWidget(filter_);
    advanced_ = Button(Ui("筛选", "Filters", "絞り込み"), "advancedFilters");
    advanced_->setProperty("command", "ui.filters");
    advanced_->setCheckable(true);
    order->first->addWidget(advanced_);
    connect(advanced_, &QPushButton::clicked, this, &LibraryWindow::EditFilters);
    order->first->addStretch();
    sort_ = new QComboBox;
    sort_->setObjectName("librarySort");
    sort_->setAccessibleName(Ui("排序方式", "Sort by", "並び順"));
    sort_->addItem(Ui("标题", "Title", "タイトル"), "title");
    sort_->addItem(Ui("添加时间", "Date added", "追加日"), "created_at");
    sort_->addItem(Ui("最近游玩", "Last played", "最終プレイ"), "last_played");
    sort_->addItem(Ui("累计时长", "Play time", "プレイ時間"), "play_seconds");
    sort_->addItem(Ui("发售日期", "Release date", "発売日"), "released");
    sort_->setCurrentIndex(qMax(0, sort_->findData(settings_.value("sort"))));
    order->second->addWidget(sort_);
    direction_ = Button("");
    direction_->setObjectName("sortDirection");
    direction_->setCheckable(true);
    direction_->setChecked(settings_.value("descending", false).toBool());
    order->second->addWidget(direction_);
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
    order->second->addWidget(manualOrder_);
    layout->addWidget(order);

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
    emptyMessage_->setWordWrap(true);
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
    connect(games, &QListWidget::itemClicked, this,
            [this]
            {
                if (items_->OpenOnClick() && items_->CanActivate())
                {
                    OpenGamePage();
                }
            });
    connect(games, &QListWidget::itemDoubleClicked, this,
            [this]
            {
                OpenGamePage();
            });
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
    LayoutDetails();
}

void LibraryWindow::LayoutDetails()
{
    const bool page = !pageGame_.empty();
    const bool split = items_->Compact();
    // 主页复用同一组作品操作。隐藏浏览区时保留筛选、选中项和滚动位置。
    browser_->setVisible(!page);
    pageButton_->setIcon(page ? Symbol(*this, Glyph::Back) : QIcon());
    pageButton_->setText(page ? Ui("返回", "Back", "戻る") : Ui("作品主页", "Game page", "作品ページ"));
    art_->setToolTip(page ? QString()
                          : Ui("双击进入作品主页", "Double-click to open the game page",
                               "ダブルクリックで作品ページを開く"));
    detailBody_->setDirection(page ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    detailBody_->setSpacing(page ? 28 : 10);
    panes_->setHandleWidth(split ? 6 : 0);
    panes_->handle(1)->setEnabled(split);
    details_->setMaximumWidth(page || split ? QWIDGETSIZE_MAX : 316);
    title_->setWordWrap(page || split);
    subtitle_->setWordWrap(page || split);
    art_->setFixedSize(260, page ? 347 : split ? 200 : 128);
    details_->verticalScrollBar()->setValue(0);
    if (page)
    {
        return;
    }
    if (!split || !panes_->restoreState(settings_.value("split/widths").toByteArray()))
    {
        panes_->setSizes(QList<int>() << 520 << (split ? 460 : 316));
    }
}

void LibraryWindow::OpenGamePage(const std::string& homeGame)
{
    if (!homeGame.empty())
    {
        OpenGame(homeGame);
    }
    const auto* game = Current();
    if (!game || (!homeGame.empty() && game->id != homeGame))
    {
        return;
    }
    if (std::holds_alternative<Error>(library_.Show(game->id, game->revision)))
    {
        Refresh();
        return;
    }
    pageGame_ = game->id;
    pageFromHome_ = !homeGame.empty();
    ShowDetails();
    pageButton_->setFocus(Qt::OtherFocusReason);
}

QScrollArea* LibraryWindow::Details()
{
    auto* scroll = new QScrollArea;
    scroll->setObjectName("gameDetails");
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFixedWidth(316);
    auto* panel = new QWidget;
    panel->setObjectName("panel");
    scroll->setWidget(panel);
    auto* outer = new QVBoxLayout(panel);
    outer->setContentsMargins(23, 22, 23, 22);
    outer->setSpacing(10);
    auto* actions = new QHBoxLayout;
    pageButton_ = Button("", "gamePage");
    pageButton_->setProperty("command", "ui.gamePage");
    actions->addWidget(pageButton_);
    connect(pageButton_, &QPushButton::clicked, this,
            [this]
            {
                if (pageGame_.empty())
                {
                    OpenGamePage();
                }
                else if (pageFromHome_)
                {
                    homeButton_->click();
                }
                else
                {
                    const int position = items_->verticalScrollBar()->value();
                    pageGame_.clear();
                    ShowDetails();
                    items_->setFocus(Qt::ShortcutFocusReason);
                    // QSplitter 重新展开列表时会重排网格，先恢复滚动范围再定位。
                    items_->doItemsLayout();
                    items_->verticalScrollBar()->setValue(position);
                    items_->scrollToItem(items_->currentItem());
                }
            });
    actions->addStretch();
    auto* more = Button("", "link");
    more->setIcon(Symbol(*this, Glyph::More));
    more->setAccessibleName(Ui("更多作品操作", "More actions", "その他の操作"));
    more->setToolTip(more->accessibleName());
    auto* cover = Button(Ui("封面…", "Cover…", "表紙…"), "editCover");
    cover->setAccessibleName(Ui("更换或裁剪封面", "Change or crop cover", "表紙の変更・切り抜き"));
    actions->addWidget(cover);
    connect(cover, &QPushButton::clicked, this, &LibraryWindow::ChooseCover);
    actions->addWidget(more);
    outer->addLayout(actions);
    auto* menu = new QMenu(panel);
    gameMenu_ = menu;
    launch_ = menu->addAction(QString(), this,
                              [this]
                              {
                                  StartGame();
                              });
    launch_->setObjectName("game.launch");
    menu->addAction(Ui("打开游戏目录", "Open game folder", "ゲームフォルダーを開く"), this,
                    &LibraryWindow::OpenGameFolder)
        ->setObjectName("ui.gameFolder");
    favorite_ = menu->addAction(QString(), this,
                                [this]
                                {
                                    if (Current() && !collections_.empty())
                                    {
                                        SetMember("favorites", !collections_.front().Contains(Current()->id));
                                    }
                                });
    favorite_->setObjectName("ui.favorite");
    auto* membership =
        menu->addAction(Ui("分类…", "Collections…", "分類…"), this, &LibraryWindow::Membership);
    membership->setObjectName("ui.collections");
    menu->addSeparator();
    auto* sessions = menu->addAction(Ui("游玩记录与计时", "Play history", "プレイ履歴"), this,
                                     &LibraryWindow::ShowSessions);
    sessions->setObjectName("session.list");
    auto* saves = menu->addAction(Ui("存档与快照", "Saves", "セーブ"), this,
                                  [this]
                                  {
                                      ShowSaves();
                                  });
    saves->setObjectName("save.list");
    auto* journal = menu->addMenu(Ui("记录与截图", "Journal", "記録・スクリーンショット"));
    review_ = journal->addAction(QString(), this, &LibraryWindow::EditReview);
    review_->setObjectName("review.show");
    auto* routes = journal->addAction(Ui("路线与笔记", "Routes and notes", "ルート・メモ"), this,
                                      &LibraryWindow::ShowJournal);
    routes->setObjectName("route.list");
    auto* gallery = journal->addAction(Ui("截图", "Screenshots", "スクリーンショット"), this,
                                       [this]
                                       {
                                           ShowGallery();
                                       });
    gallery->setObjectName("screenshot.list");
    menu->addSeparator();
    auto* info = menu->addMenu(Ui("资料与封面", "Metadata and cover", "作品情報と表紙"));
    auto* blur = info->addAction(Ui("模糊此作品封面", "Blur this cover", "この表紙をぼかす"));
    blur->setCheckable(true);
    connect(info, &QMenu::aboutToShow, this,
            [this, blur]
            {
                blur->setChecked(Current() && settings_.value("blur/" + Text(Current()->id), false).toBool());
            });
    connect(blur, &QAction::triggered, this,
            [this](bool checked)
            {
                if (const auto* game = Current())
                {
                    const auto id = Text(game->id);
                    settings_.setValue("blur/" + id, checked);
                    InvalidateCover(CoverPath(directory_, id));
                    Refresh("", true);
                }
            });
    info->addAction(Ui("补全资料…", "Fill metadata…", "資料補完…"), this,
                    [this]
                    {
                        FillMetadata(true);
                    })
        ->setObjectName("ui.fillSelected");
    info->addAction(Ui("作品资料与来源…", "Metadata and sources…", "作品情報と取得元…"), this,
                    &LibraryWindow::EditMetadata)
        ->setObjectName("metadata.show");
    info->addAction(Ui("角色与声优…", "Characters and cast…", "キャラクターと声優…"), this,
                    &LibraryWindow::ShowCast)
        ->setObjectName("ui.cast");
    info->addAction(Ui("预览封面", "Preview cover", "表紙のプレビュー"), this, &LibraryWindow::PreviewCover)
        ->setObjectName("ui.preview");
    info->addAction(Ui("更换或裁剪封面…", "Change or crop cover…", "表紙の変更・切り抜き…"), this,
                    &LibraryWindow::ChooseCover)
        ->setObjectName("ui.cover");
    info->addAction(Ui("编辑作品", "Edit game", "作品の編集"), this,
                    [this]()
                    {
                        EditGame(Action::Edit);
                    })
        ->setObjectName("game.update");
    auto* programs = menu->addMenu(Ui("管理程序", "Manage programs", "プログラムの管理"));
    programs
        ->addAction(Ui("重新定位所选程序…", "Locate program…", "プログラムの再指定…"), this,
                    &LibraryWindow::RelocateProgram)
        ->setObjectName("game.relocate");
    programs
        ->addAction(Ui("解绑所选程序…", "Unlink program…", "プログラムの登録解除…"), this,
                    &LibraryWindow::UnlinkProgram)
        ->setObjectName("game.unlink");
#ifdef _WIN32
    programs
        ->addAction(Ui("卸载本机游戏…", "Uninstall locally…", "この端末からアンインストール…"), this,
                    &LibraryWindow::UninstallProgram)
        ->setObjectName("game.uninstall");
#endif
    programs
        ->addAction(Ui("关联程序", "Link program", "プログラムの登録"), this,
                    [this]()
                    {
                        EditGame(Action::Install);
                    })
        ->setObjectName("game.install");
    menu->addSeparator();
    auto* manage = menu->addMenu(Ui("更多操作", "More actions", "その他の操作"));
    manage->addAction(Ui("隐藏作品…", "Hide game…", "作品を非表示…"), this, &LibraryWindow::HideGame);
    manage
        ->addAction(Ui("移出游戏库…", "Remove from library…", "ライブラリから外す…"), this,
                    &LibraryWindow::RemoveGame)
        ->setObjectName("game.remove");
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
    art_ = new DetailCover;
    art_->setObjectName("detailCover");
    detailBody_ = new QBoxLayout(QBoxLayout::TopToBottom);
    outer->addLayout(detailBody_);
    detailBody_->addWidget(art_, 0, Qt::AlignHCenter | Qt::AlignTop);
    auto* layout = new QVBoxLayout;
    layout->setSpacing(10);
    detailBody_->addLayout(layout, 1);
    title_ = Label("", "title");
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(title_);
    subtitle_ = Label("");
    subtitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(subtitle_);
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
    programs
        ->addAction(Ui("审阅启动方案…", "Review launch preset…", "起動設定の確認…"), reviewPreset_,
                    &QPushButton::click)
        ->setObjectName("ui.reviewLaunch");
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
    primary_ = Button("", "primary");
    primary_->setFixedHeight(42);
    layout->addWidget(primary_);
    connect(primary_, &QPushButton::clicked, this,
            [this]
            {
                if (programs_->currentIndex() < 0)
                {
                    programs_->showPopup();
                }
                else if (programs_->currentData().toString().isEmpty())
                {
                    EditGame(Action::Install);
                }
                else
                {
                    launch_->trigger();
                }
            });
#ifdef Q_OS_WIN
    saveMonitor_ = Button("", "link");
    saveMonitor_->setObjectName("launchSaveMonitor");
    saveMonitor_->hide();
    layout->addWidget(saveMonitor_);
    connect(saveMonitor_, &QPushButton::clicked, this, &LibraryWindow::ReviewSaveMonitor);
#endif
    auto* history = new QHBoxLayout;
    history->addWidget(ActionButton(sessions));
    history->addWidget(ActionButton(saves));
    layout->addLayout(history);
    auto* summary = new QHBoxLayout;
    status_ = new QComboBox;
    status_->setObjectName("playStatus");
    status_->setAccessibleName(Ui("游玩状态", "Play status", "プレイ状態"));
    AddStatuses(*status_);
    connect(status_, &QComboBox::activated, this, &LibraryWindow::ChangePlayStatus);
    summary->addWidget(status_);
    summary->addStretch();
    auto* metadata = Button(Ui("资料与来源", "Metadata", "作品情報"), "link");
    summary->addWidget(metadata);
    layout->addLayout(summary);
    connect(metadata, &QPushButton::clicked, this, &LibraryWindow::EditMetadata);
    auto* organize = new QHBoxLayout;
    auto* favorite = ActionButton(favorite_);
    organize->addWidget(favorite);
    organize->addStretch();
    organize->addWidget(ActionButton(membership));
    layout->addLayout(organize);
    items_->QuickActions(primary_, favorite, menu);
    pageInfo_ = new QWidget;
    auto* full = new QVBoxLayout(pageInfo_);
    full->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(pageInfo_);
    pageSummary_ = Label("");
    pageSummary_->setWordWrap(true);
    pageSummary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    full->addWidget(pageSummary_);
    relatedPanel_ = new QWidget(panel);
    relatedLayout_ = new QVBoxLayout(relatedPanel_);
    relatedLayout_->setContentsMargins(0, 0, 0, 0);
    relatedLayout_->setSpacing(2);
    relatedLayout_->addWidget(
        Label(Ui("关联作品 · 点击查看", "Related games · Browse", "関連作品 · クリックして表示"), "caption"));
    relatedPanel_->hide();
    full->addWidget(relatedPanel_);
    full->addWidget(ActionButton(review_), 0, Qt::AlignLeft);
    personal_ = Label("");
    personal_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    full->addWidget(personal_);
    auto* notes = new QHBoxLayout;
    notes->addWidget(ActionButton(routes));
    notes->addWidget(ActionButton(gallery));
    full->addLayout(notes);
    description_ = Label("", "gameDescription");
    description_->setWordWrap(true);
    description_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    description_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    full->addWidget(description_);
    full->addSpacing(12);
    auto* identifiers = Button(Ui("安装路径与标识", "Path and IDs", "パスと ID"), "link");
    identifiers->setCheckable(true);
    full->addWidget(identifiers, 0, Qt::AlignLeft);
    auto* extra = new QWidget;
    extra->hide();
    auto* technical = new QVBoxLayout(extra);
    technical->setContentsMargins(0, 0, 0, 0);
    full->addWidget(extra);
    connect(identifiers, &QPushButton::toggled, extra, &QWidget::setVisible);
    technical->addWidget(path_);
    added_ = Label("");
    full->addWidget(added_);
    identity_ = Label("", "small");
    identity_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    identity_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    technical->addWidget(identity_);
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
    pageGame_.clear();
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
#ifdef Q_OS_WIN
            saveWatches_.clear();
#endif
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
            history_.clear();
            ForgetPage(Page::Statistics);
            ForgetPage(Page::Sync);
            if (page_ == Page::Sync || page_ == Page::Statistics)
            {
                Navigate(Page::Library, false);
            }
        }
        privacyGeneration_ = *revision;
    }
    if (!selectId.empty() && page_ != Page::Library)
    {
        libraryStamp_.clear();
        Navigate(Page::Library);
    }
    UpdateRules();
    UpdateCollections();
    advanced_->setChecked(Filtered());
    if (auto* page = home_->takeWidget())
    {
        page->hide();
        page->deleteLater();
    }
    if (page_ == Page::Home)
    {
        ShowHome();
    }
    if (page_ != Page::Statistics)
    {
        ForgetPage(Page::Statistics);
    }
    if (page_ != Page::Sync)
    {
        syncDirty_ = true;
    }
    const auto stamp = library_.ActivityStamp();
    libraryStamp_ = std::holds_alternative<std::string>(stamp) ? std::get<std::string>(stamp) : "";
    homeStamp_ = libraryStamp_;
    const auto id = selectId.empty() && Current() ? Current()->id : selectId;
    direction_->setIcon(Symbol(*this, direction_->isChecked() ? Glyph::Down : Glyph::Up));
    direction_->setText(direction_->isChecked() ? Ui("降序", "Desc", "降順") : Ui("升序", "Asc", "昇順"));
    LibraryView view;
    view.include_activity = true;
    view.include_details = settings_.value("cards/density", 1).toInt() == 2;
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
    else if (!collections_.empty() && settings_.value("cards/pin", false).toBool())
    {
        // 手工分类有独立顺序。置顶只对普通结果做稳定分组。
        const auto& favorites = collections_.front().games;
        const std::set<std::string_view> saved(favorites.begin(), favorites.end());
        std::stable_partition(games.begin(), games.end(),
                              [&](const Game& game)
                              {
                                  return saved.contains(game.id);
                              });
    }
    const std::vector<std::string> emptyFavorites;
    items_->SetGames(std::move(games), id, preserveSelection,
                     collections_.empty() ? emptyFavorites : collections_.front().games);
    count_->setText(QString(Ui("%1 部作品", items_->count() == 1 ? "%1 game" : "%1 games", "%1 作品"))
                        .arg(items_->count()));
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
    // 刷新可能移除、隐藏或筛掉原作品，不让主页悄悄切换到列表首项。
    if (!game || game->id != pageGame_)
    {
        pageGame_.clear();
    }
    const bool page = !pageGame_.empty();
    if (browser_->isHidden() != page)
    {
        LayoutDetails();
    }
    pageInfo_->setVisible(page);
    pageSummary_->clear();
    pageSummary_->hide();
    description_->clear();
    description_->hide();
    const auto selected = items_->selectedItems().size();
    fillSelected_->setEnabled(page_ == Page::Library && selected > 0);
    batch_->setVisible(page_ == Page::Library && selected > 1);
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
        art_->SetImage(QPixmap());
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
    const bool fullTitle = page || items_->Compact();
    subtitle_->setText(fullTitle ? subtitle
                                 : subtitle_->fontMetrics().elidedText(subtitle, Qt::ElideRight, 256));
    if (page)
    {
        const auto metadata = library_.GetMetadata(game->id);
        QStringList summary;
        summary << QString(Ui("累计时长  %1", "Play time  %1", "プレイ時間  %1"))
                       .arg(history::Duration(game->play_seconds));
        if (!game->last_played.empty())
        {
            summary << QString(Ui("最近游玩  %1", "Last played  %1", "最終プレイ  %1"))
                           .arg(history::Time(game->last_played));
        }
        if (const auto* info = std::get_if<Metadata>(&metadata))
        {
            for (const auto* key : {"developer", "released"})
            {
                if (const auto it = info->fields.find(key); it != info->fields.end())
                {
                    summary << Text(it->second.value).simplified();
                }
            }
            if (const auto it = info->fields.find("description"); it != info->fields.end())
            {
                description_->setText(Text(it->second.value));
                description_->show();
            }
        }
        pageSummary_->setText(summary.join("   ·   "));
        pageSummary_->setVisible(!summary.isEmpty());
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
                    search->setToolTip(Ui("先查看本地匹配，可按需联网预览",
                                          "Check your library first, then preview online",
                                          "ライブラリを確認し、必要に応じてオンラインでプレビュー"));
                    search->setStyleSheet("text-align: left;");
                    relatedLayout_->addWidget(search);
                    connect(search, &QPushButton::clicked, this,
                            [this, relatedTitle, source = Text(related->second.source)]
                            {
                                ShowMetadata(relatedTitle, source, true);
                            });
                }
                relatedPanel_->setVisible(!seen.isEmpty());
            }
        }
    }
    title_->setToolTip(Qt::convertFromPlainText(title));
    title_->setText(fullTitle ? title : title_->fontMetrics().elidedText(title, Qt::ElideRight, 256));
    const auto& status = StatusFor(Text(game->status));
    status_->setCurrentIndex(status_->findData(Text(game->status)));
    status_->setStyleSheet(
        QString("color: %1;").arg(ReadableColor(QColor(status.color), palette().base().color()).name()));
    const auto date = QDateTime::fromString(Text(game->created_at), Qt::ISODateWithMs).toLocalTime();
    added_->setText(Ui("添加于  ", "Added  ", "追加日  ") + date.toString("yyyy-MM-dd"));
    QPixmap banner(art_->size() * devicePixelRatioF());
    banner.setDevicePixelRatio(devicePixelRatioF());
    banner.fill(Qt::transparent);
    QPainter painter(&banner);
    painter.setRenderHint(QPainter::Antialiasing);
    QPixmap backdrop;
    const Journal journal(library_.File());
    if (page)
    {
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
    }
    const auto gallery = journal.Gallery(game->id);
    if (const auto* result = std::get_if<Journal::Json>(&gallery))
    {
        for (const auto& shot : result->at("items"))
        {
            if (shot.value("background", false) && !BlurCover(settings_, Text(game->id)))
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
               backdrop.isNull() ? CoverOpacity(*game) : 1.0, !backdrop.isNull());
    painter.end();
    const bool animate = isVisible() && settings_.value("animation", true).toBool() &&
                         !settings_.value("performance", false).toBool();
    art_->SetImage(banner, animate);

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
    programs_->setVisible(programs_->count() > 1 || programs_->currentIndex() < 0);
    primary_->setToolTip(Qt::convertFromPlainText(programs_->currentText() + "\n" + path));
    missingProgram_ = !path.isEmpty() && !QFileInfo(path).isFile();
    const auto installation = programs_->currentData().toString().toStdString();
    for (auto* action : gameMenu_->findChildren<QAction*>())
    {
        if (action->objectName() == "save.list" || action->objectName() == "game.relocate" ||
            action->objectName() == "game.unlink" || action->objectName() == "game.uninstall" ||
            action->objectName() == "ui.gameFolder")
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
    launchPresets_->setEnabled(true);
    reviewPreset_->setEnabled(!installation.empty());
    if (!installation.empty())
    {
        const LaunchPresets presets(library_, installation);
        const auto result = presets.List();
        if (const auto* error = std::get_if<Error>(&result))
        {
            launchPresets_->addItem(ErrorText(*error));
            launchPresets_->setItemData(0, Text(error->code), Qt::ToolTipRole);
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
    // 只有直接启动时无需常驻方案选择器，审阅仍可从管理程序打开。
    const bool choose = launchPresets_->count() > 1 || !launchPresets_->isEnabled();
    launchPresets_->setVisible(choose);
    reviewPreset_->setVisible(choose);
    gameMenu_->findChild<QAction*>("ui.reviewLaunch")->setEnabled(reviewPreset_->isEnabled());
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
    const auto title = Text(game->display_title.empty() ? game->title : game->display_title);
    preview.setWindowTitle(title);
    preview.setObjectName("coverPreview");
    auto* layout = new QVBoxLayout(&preview);
    auto* image = new QLabel;
    image->setPixmap(ScaledCover(directory_, *game, size() * 0.8));
    layout->addWidget(image);
    auto* name = Label(title);
    name->setToolTip(Qt::convertFromPlainText(title));
    name->setWordWrap(true);
    name->setMaximumWidth(qMax(300, image->pixmap().width()));
    name->setAlignment(Qt::AlignCenter);
    layout->addWidget(name, 0, Qt::AlignHCenter);
    preview.exec();
}

void LibraryWindow::Report(const Error& error)
{
    QMessageBox::warning(this, Text(error.code), ErrorText(error));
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
    UpdateSaveMonitor(id);
    launch_->setText(state_ == RunState::Running
                         ? Ui("运行中 · 切回游戏", "Running · Switch to game", "実行中 · ゲームに戻る")
                     : state_ == RunState::Starting ? Ui("正在启动…", "Starting…", "起動中…")
                                                    : Ui("启动游戏", "Play", "ゲームを起動"));
#else
    launch_->setText(state_ == RunState::Running    ? Ui("运行中", "Running", "実行中")
                     : state_ == RunState::Starting ? Ui("正在启动…", "Starting…", "起動中…")
                                                    : Ui("启动游戏", "Play", "ゲームを起動"));
#endif
    if (missingProgram_ && !id.empty() && state_ == RunState::Idle)
    {
        launch_->setText(Ui("修复游戏路径…", "Repair game path…", "ゲームのパスを修正…"));
    }
    primary_->setEnabled(id.empty() || launch_->isEnabled());
    primary_->setText(!id.empty() ? launch_->text()
                      : programs_->currentIndex() < 0
                          ? Ui("选择安装实例…", "Choose installation…", "インストール先の選択…")
                          : Ui("关联程序…", "Link program…", "プログラムの登録…"));
}

void LibraryWindow::StartGame([[maybe_unused]] bool automaticMonitor)
{
    const auto* game = Current();
    if (!game || !launch_->isEnabled())
    {
        return;
    }
    const auto id = programs_->currentData().toString().toStdString();
    if (missingProgram_ && state_ == RunState::Idle)
    {
        RelocateProgram();
        return;
    }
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
    if (automaticMonitor && settings_.value("autoSaveMonitor", true).toBool())
    {
        MonitorLaunch(gameId, request);
        return;
    }
#endif
    LaunchConfirmed(gameId, request);
}

void LibraryWindow::LaunchConfirmed(const std::string& gameId, const LaunchRequest& request)
{
    RunAsync(
        *this,
        [library = library_, gameId, request]
        {
            return Launch(library, gameId, request);
        },
        [this, id = request.installation_id](const Result<LaunchInfo>& result)
        {
            launching_.erase(id);
#ifdef Q_OS_WIN
            if (std::holds_alternative<Error>(result))
            {
                saveWatches_.erase(id);
            }
#endif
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
    ApplyTheme(*this, settings_);
}
