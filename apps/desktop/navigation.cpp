#include "components/widgets.hpp"
#include "library_window.hpp"

#include "artwork.hpp"
#include "batch_metadata.hpp"
#include "components/motion.hpp"
#include "game_list.hpp"
#include "program.hpp"
#include "subject.hpp"
#include "sync.hpp"
#include "ui.hpp"
#include <QFileDialog>

#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>

#include <QStyleOptionButton>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#ifdef Q_OS_WIN
#include <windows.h>
#include <windowsx.h>
#endif

namespace
{
using namespace atri;

// 右侧为平台的最小化、最大化、关闭按钮留出空间。
constexpr int captionWidth = 150;
constexpr int railWidth = 64;
constexpr int navigationSize = 40;

enum class Icon
{
    Toggle,
    Home,
    Library,
    Stats,
    Collections,
    Sync,
    Settings
};

// 由主题提供前景色，图标按逻辑像素绘制，缩放和切换主题时无需重新生成位图。
class NavigationButton final : public QPushButton
{
  public:
    NavigationButton(Icon icon, const QString& text, const QString& name) : QPushButton(text), icon_(icon)
    {
        setObjectName(name);
        setProperty("navigation", true);
        setAccessibleName(text);
        setToolTip(text);
        setFixedHeight(navigationSize);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QStyleOptionButton option;
        initStyleOption(&option);
        option.text.clear();
        QPainter painter(this);
        style()->drawControl(QStyle::CE_PushButton, &option, &painter, this);
        const auto color = palette().color(isChecked() || underMouse() ? QPalette::Accent : QPalette::Text);
        painter.setPen(color);
        const bool compact = width() < railWidth;
        if (!compact)
        {
            painter.drawText(rect().adjusted(43, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, text());
        }
        if (icon_ == Icon::Sync && property("attention").toBool())
        {
            painter.setBrush(palette().color(QPalette::Accent));
            painter.setPen(Qt::NoPen);
            painter.drawEllipse(QPoint(width() - 9, 8), 4, 4);
        }
        painter.translate(compact ? (width() - 20) / 2 : 12, (height() - 20) / 2);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        switch (icon_)
        {
        case Icon::Toggle:
            painter.drawRoundedRect(QRectF(2, 3, 16, 14), 2, 2);
            painter.drawLine(8, 3, 8, 17);
            break;
        case Icon::Home:
            painter.drawPolyline(QPolygon() << QPoint(2, 9) << QPoint(10, 2) << QPoint(18, 9));
            painter.drawPolyline(QPolygon()
                                 << QPoint(4, 8) << QPoint(4, 17) << QPoint(8, 17) << QPoint(8, 12)
                                 << QPoint(12, 12) << QPoint(12, 17) << QPoint(16, 17) << QPoint(16, 8));
            break;
        case Icon::Library:
            for (int x : {3, 11})
            {
                for (int y : {3, 11})
                {
                    painter.drawRoundedRect(QRectF(x, y, 6, 6), 1, 1);
                }
            }
            break;
        case Icon::Stats:
            painter.drawLine(4, 16, 4, 11);
            painter.drawLine(10, 16, 10, 4);
            painter.drawLine(16, 16, 16, 7);
            break;
        case Icon::Sync:
            painter.drawPolyline(QPolygon() << QPoint(3, 6) << QPoint(17, 6) << QPoint(13, 2));
            painter.drawPolyline(QPolygon() << QPoint(17, 14) << QPoint(3, 14) << QPoint(7, 18));
            break;
        case Icon::Collections:
            if (!isChecked())
            {
                painter.translate(10, 10);
                painter.rotate(-90);
                painter.translate(-10, -10);
            }
            painter.drawPolyline(QPolygon() << QPoint(5, 8) << QPoint(10, 13) << QPoint(15, 8));
            break;
        case Icon::Settings:
            painter.drawEllipse(QPoint(10, 10), 6, 6);
            painter.drawEllipse(QPoint(10, 10), 2, 2);
            painter.translate(10, 10);
            for (int i = 0; i < 8; ++i)
            {
                painter.drawLine(0, 6, 0, 8);
                painter.rotate(45);
            }
        }
    }

  private:
    Icon icon_;
};
} // namespace

#ifdef Q_OS_WIN
bool LibraryWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result)
{
    const auto* event = static_cast<MSG*>(message);
    if (hotkey_ && event->message == WM_HOTKEY && event->wParam == 9)
    {
        CaptureWindow();
        *result = 0;
        return true;
    }
    if ((event->message == WM_NCACTIVATE || event->message == WM_NCPAINT) &&
        windowFlags().testFlag(Qt::ExpandedClientAreaHint) && !IsIconic(event->hwnd))
    {
        // 扩展客户区已覆盖标题栏。Windows 10 在激活和重绘边框时仍会把旧式标题画到工具栏上。
        // 让系统继续处理激活，lParam = -1 阻止它重画标题。窗口按钮仍由 Qt 平台层绘制。
        *result = event->message == WM_NCACTIVATE
                      ? DefWindowProcW(event->hwnd, WM_NCACTIVATE, event->wParam, -1)
                      : 0;
        return true;
    }
    if (event->message == WM_NCHITTEST && header_ && windowFlags().testFlag(Qt::ExpandedClientAreaHint))
    {
        POINT point{GET_X_LPARAM(event->lParam), GET_Y_LPARAM(event->lParam)};
        ScreenToClient(event->hwnd, &point);
        const auto pos = header_->mapFrom(this, (QPointF(point.x, point.y) / devicePixelRatioF()).toPoint());
        const int border = isMaximized() ? 0 : 8;
        // 边缘缩放和系统按钮由平台处理，只有标题栏空白区与标识可以拖动、双击。
        if (header_->rect().adjusted(border, border, -captionWidth, 0).contains(pos))
        {
            const auto* child = header_->childAt(pos);
            *result = !child || qobject_cast<const QLabel*>(child) ? HTCAPTION : HTCLIENT;
            return true;
        }
    }
    return QWidget::nativeEvent(type, message, result);
}
#endif

QWidget* LibraryWindow::Header()
{
    auto* header = new QWidget;
    header->setObjectName("header");
    auto* row = new QHBoxLayout(header);
    const bool integrated = windowFlags().testFlag(Qt::ExpandedClientAreaHint);
    row->setContentsMargins(16, 10, integrated ? captionWidth : 16, 10);
    row->setSpacing(8);
    if (integrated)
    {
        auto* icon = new QLabel;
        icon->setPixmap(BrandIcon().pixmap(QSize(30, 30), devicePixelRatioF()));
        row->addWidget(icon);
        auto* brand = desktop::Label(brandName, desktop::TextRole::Body, "brand");
        brand->setMinimumWidth(122);
        row->addWidget(brand);
    }
    back_ = desktop::Button({}, "navigateBack");
    back_->setIcon(Symbol(Glyph::Back));
    back_->setAccessibleName(Ui("返回", "Back", "戻る"));
    back_->setToolTip(back_->accessibleName());
    back_->setFixedWidth(38);
    back_->hide();
    row->addWidget(back_);
    connect(back_, &QPushButton::clicked, this, &LibraryWindow::Back);
    search_ = new QLineEdit;
    desktop::SetupSearch(*search_,
                         Ui("搜索标题、拼音、别名或标签    Ctrl+F",
                            "Titles, pinyin, aliases or tags    Ctrl+F",
                            "タイトル・ピンイン・別名・タグ    Ctrl+F"),
                         Ui("搜索作品", "Search games", "作品を検索"));
    search_->setAcceptDrops(false);
    search_->setMaximumWidth(360);
    search_->setToolTip(search_->placeholderText());
    row->addWidget(search_, 2);
    row->addStretch(1);
    metadataProgress_ = desktop::Label({});
    metadataProgress_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    metadataProgress_->hide();
    row->addWidget(metadataProgress_, 1);
    auto* actions = new QWidget;
    actions->setObjectName("addActions");
    auto* split = new QHBoxLayout(actions);
    split->setContentsMargins(0, 0, 0, 0);
    split->setSpacing(0);
    auto* add = new QToolButton;
    add->setObjectName("addGame");
    split->addWidget(add);
    auto* menu = new QToolButton;
    menu->setObjectName("addMenu");
    menu->setFixedWidth(32);
    menu->setIcon(Symbol(Glyph::Chevron, true));
    menu->setAccessibleName(Ui("更多添加方式", "More ways to add", "その他の追加方法"));
    menu->setToolTip(menu->accessibleName());
    menu->setPopupMode(QToolButton::InstantPopup);
    auto* create = new QMenu(menu);
    menu->setMenu(create);
    split->addWidget(menu);
    auto* game = create->addAction(Ui("添加作品", "Add game", "作品追加"), this,
                                   [this]
                                   {
                                       AddGame();
                                   });
    game->setObjectName("game.add");
    game->setShortcut(QKeySequence::New);
    add->setDefaultAction(game);
    add->setToolTip(Ui("添加作品，展开菜单可扫描游戏库", "Add a game or open the menu to scan",
                       "作品を追加、メニューからスキャン"));
    create->removeAction(game);
    content_->addAction(game);
    create->addAction(Ui("选择游戏程序…", "Choose program…", "プログラムを選択…"), this,
                      [this]
                      {
                          AddGames(QFileDialog::getOpenFileNames(this, brandName, {}, ScanFilter(), nullptr,
                                                                 QFileDialog::DontResolveSymlinks));
                      });
    create->addAction(Ui("选择游戏文件夹…", "Choose folder…", "フォルダーを選択…"), this,
                      [this]
                      {
                          const auto path = QFileDialog::getExistingDirectory(this, brandName);
                          if (!path.isEmpty())
                          {
                              AddGame(path);
                          }
                      });
    create
        ->addAction(Ui("扫描游戏库…", "Scan library…", "ライブラリをスキャン…"), this,
                    [this]
                    {
                        Scan(QString());
                    })
        ->setObjectName("library.scan");
    create->addAction(Ui("导入 Steam…", "Import Steam…", "Steam から追加…"), this,
                      [this]
                      {
                          Scan({}, true);
                      });
    create->addAction(Ui("手动建档…", "Add manually…", "手動で追加…"), this,
                      [this]
                      {
                          AddGame({}, true);
                      });
    row->addWidget(actions);
    auto* more = desktop::Button({}, "headerMore", desktop::ButtonRole::Tertiary);
    more->setIcon(Symbol(Glyph::More));
    more->setAccessibleName(Ui("更多", "More", "その他"));
    more->setToolTip(more->accessibleName());
    more->setFixedWidth(36);
    auto* options = new QMenu(more);
    more->setMenu(options);
    auto* commands = options->addAction(Ui("命令面板", "Command palette", "コマンドパレット"), this,
                                        &LibraryWindow::ShowCommands);
    commands->setObjectName("commands");
    commands->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
    commands->setAutoRepeat(false);
    auto* reload = options->addAction(Ui("刷新", "Refresh", "更新"), this,
                                      [this]
                                      {
                                          Refresh();
                                      });
    reload->setObjectName("ui.refresh");
    reload->setShortcut(QKeySequence::Refresh);
    auto* fill = options->addMenu(Ui("补全资料", "Fill metadata", "資料補完"));
    fillSelected_ = fill->addAction(Ui("所选作品…", "Selected games…", "選択作品…"), this,
                                    [this]
                                    {
                                        FillMetadata(true);
                                    });
    fill->addAction(Ui("全部可见作品…", "All visible games…", "表示可能な全作品…"), this,
                    [this]
                    {
                        FillMetadata(false);
                    });
    row->addWidget(more);
    // 菜单关闭时也保留快捷键，并向命令面板提供相同的操作。
    content_->addActions(create->actions());
    content_->addActions(options->actions());
    connect(new QShortcut(QKeySequence::Find, header), &QShortcut::activated, search_,
            [this]()
            {
                if (page_ == Page::Settings)
                {
                    auto* input = pages_.at(page_)->findChild<QLineEdit*>("settingsSearch");
                    input->setFocus();
                    input->selectAll();
                    return;
                }
                Navigate(Page::Library);
                if (!pageGame_.empty())
                {
                    pageGame_.clear();
                    ShowDetails();
                }
                search_->setFocus();
                search_->selectAll();
            });
    connect(search_, &QLineEdit::returnPressed, this,
            [this]
            {
                if (!items_->isEnabled())
                {
                    // 回车可能早于后台检索完成，只有焦点仍在输入框时才移交给新结果。
                    search_->setProperty("focusResults", true);
                }
                else if (items_->isVisible())
                {
                    items_->setFocus(Qt::ShortcutFocusReason);
                }
            });
    auto* back = new QShortcut(QKeySequence(Qt::Key_Escape), header);
    back->setAutoRepeat(false);
    connect(back, &QShortcut::activated, this,
            [this]
            {
                if (page_ != Page::Library || !pageGame_.empty())
                {
                    Back();
                }
                else if (items_->selectedItems().size() > 1)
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
    searchDelay_ = new QTimer(header);
    searchDelay_->setSingleShot(true);
    connect(searchDelay_, &QTimer::timeout, this, &LibraryWindow::SearchGames);
    connect(search_, &QLineEdit::textChanged, this,
            [this]()
            {
                pageGame_.clear();
                Navigate(Page::Library);
                search_->setProperty("focusResults", false);
                ++searchVersion_;
                searchDelay_->start(18);
                items_->setEnabled(false);
                details_->setEnabled(false);
                if (!batch_->isHidden())
                {
                    batch_->hide();
                    inspector_->hide();
                }
                fillSelected_->setEnabled(false);
                count_->setText(Ui("搜索中…", "Searching…", "検索中…"));
            });
    return header;
}

void LibraryWindow::Navigation()
{
    auto* sidebar = new QWidget;
    sidebar->setObjectName("sidebar");
    navigation_->insertWidget(0, sidebar);
    navigation_->setStretchFactor(1, 1);
    connect(navigation_, &QSplitter::splitterMoved, sidebar,
            [this, sidebar]
            {
                settings_.setValue("navigation/width", sidebar->width());
            });
    auto* column = new QVBoxLayout(sidebar);
    constexpr int inset = (railWidth - navigationSize) / 2;
    column->setContentsMargins(inset, 12, inset, 12);
    column->setSpacing(5);
    auto* toggle = new NavigationButton(Icon::Toggle, QString(), "toggleNavigation");
    column->addWidget(toggle);
    auto* pages = new QButtonGroup(sidebar);
    homeButton_ = new NavigationButton(Icon::Home, Ui("首页", "Home", "ホーム"), "openHome");
    libraryButton_ =
        new NavigationButton(Icon::Library, Ui("游戏库", "Library", "ライブラリ"), "openLibrary");
    homeButton_->setProperty("command", "ui.home");
    libraryButton_->setProperty("command", "game.list");
    homeButton_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    libraryButton_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_2));
    buttons_[Page::Library] = libraryButton_;
    buttons_[Page::Home] = homeButton_;
    column->addWidget(homeButton_);
    column->addWidget(libraryButton_);
    const auto actionButton =
        [&](Page page, Icon icon, const QString& text, const QString& id, const QString& name)
    {
        auto* action = new QAction(text, sidebar);
        action->setObjectName(id);
        content_->addAction(action);
        auto* button = new NavigationButton(icon, text, name);
        buttons_[page] = button;
        column->addWidget(button);
        connect(action, &QAction::triggered, button, &QPushButton::click);
    };
    actionButton(Page::Statistics, Icon::Stats, Ui("统计", "Stats", "統計"), "stats.year", "openStats");
    actionButton(Page::Sync, Icon::Sync, Ui("同步中心", "Sync center", "同期センター"), "ui.sync",
                 "openSyncCenter");
    syncButton_ = buttons_.at(Page::Sync);
    column->addSpacing(8);
    auto* divider = desktop::Divider();
    column->addWidget(divider);
    auto* groups =
        new NavigationButton(Icon::Collections, Ui("分类", "Collections", "分類"), "toggleCollections");
    groups->setCheckable(true);
    groups->setChecked(settings_.value("navigation/collections", true).toBool());
    column->addWidget(groups);
    auto* collections = CollectionPanel();
    column->addWidget(collections, 1);
    const int spacer = column->count();
    column->addStretch();
    actionButton(Page::Settings, Icon::Settings, Ui("设置", "Settings", "設定"), "ui.settings",
                 "openSettings");
    for (const auto& [key, button] : buttons_)
    {
        pages->addButton(button);
        button->setCheckable(true);
        connect(button, &QPushButton::clicked, this,
                [this, page = key]
                {
                    if (page == Page::Library && page_ == page)
                    {
                        collection_.clear();
                        ClearFilters();
                        Refresh();
                    }
                    else
                    {
                        Navigate(page);
                    }
                });
    }
    libraryButton_->setChecked(true);
    const auto arrange = [this, sidebar, toggle, divider, groups, collections, column, spacer](bool compact)
    {
        const int width = compact
                              ? railWidth
                              : qBound(navigationMinimum, settings_.value("navigation/width", 184).toInt(),
                                       navigationMaximum);
        auto* panes = navigation_;
        panes->handle(1)->setEnabled(false);
        panes->setHandleWidth(compact ? 0 : 7);
        motion::Animate(*sidebar, 200, sidebar->width(), width,
                        [sidebar, panes, compact, width](double value)
                        {
                            // 仅动画期间固定宽度，展开结束后交还给分隔器。
                            if (compact || qRound(value) != width)
                            {
                                sidebar->setFixedWidth(qRound(value));
                                return;
                            }
                            sidebar->setMinimumWidth(navigationMinimum);
                            sidebar->setMaximumWidth(navigationMaximum);
                            panes->setSizes(QList<int>() << width << 1);
                            panes->handle(1)->setEnabled(true);
                        });
        const auto label = compact ? Ui("展开侧栏", "Expand sidebar", "サイドバーを展開")
                                   : Ui("收起侧栏", "Collapse sidebar", "サイドバーを畳む");
        toggle->setText(label);
        toggle->setToolTip(label);
        toggle->setAccessibleName(label);
        divider->setVisible(!compact);
        groups->setVisible(!compact);
        const bool visible = !compact && groups->isChecked();
        collections->setVisible(visible);
        column->setStretch(spacer, visible ? 0 : 1);
    };
    connect(toggle, &QPushButton::clicked, this,
            [this, arrange]
            {
                const bool compact = !settings_.value("navigation/compact", false).toBool();
                settings_.setValue("navigation/compact", compact);
                arrange(compact);
            });
    connect(groups, &QPushButton::toggled, this,
            [this, arrange](bool show)
            {
                settings_.setValue("navigation/collections", show);
                arrange(false);
            });
    arrange(settings_.value("navigation/compact", false).toBool());
}

void LibraryWindow::FillMetadata(bool selection)
{
    std::vector<BatchItem> targets;
    if (selection)
    {
        for (const auto& item : items_->Selection())
        {
            auto& target = targets.emplace_back();
            target.game = item.id;
            target.context = QString::fromStdString(item.id);
        }
    }
    else
    {
        const auto games = library_.List();
        if (const auto* error = std::get_if<Error>(&games))
        {
            Report(*error);
            return;
        }
        for (const auto& game : std::get<Games>(games))
        {
            auto& target = targets.emplace_back();
            target.game = game.id;
            target.context = QString::fromStdString(game.id);
        }
    }
    if (!targets.empty())
    {
        ReviewBatch(this, library_, targets, ImportSources(PreferredLanguage(settings_)));
        Refresh("", true);
    }
}

bool LibraryWindow::SyncBusy() const
{
    const auto it = pages_.find(Page::Sync);
    return it != pages_.end() && !it->second->isEnabled();
}

void LibraryWindow::ForgetPage(Page page)
{
    const auto found = pages_.find(page);
    if (found != pages_.end())
    {
        found->second->hide();
        found->second->deleteLater();
        pages_.erase(found);
    }
}

void LibraryWindow::Back()
{
    if (page_ == Page::Library && !pageGame_.empty())
    {
        pageButton_->click();
        return;
    }
    if (!history_.empty())
    {
        const auto page = history_.back();
        history_.pop_back();
        Navigate(page, false);
    }
    else if (page_ != Page::Library)
    {
        Navigate(Page::Library, false);
    }
}

void LibraryWindow::Navigate(Page page, bool remember)
{
    buttons_.at(page)->setChecked(true);
    if (page_ == page)
    {
        return;
    }
    if (page_ == Page::Library)
    {
        libraryScroll_ = items_->verticalScrollBar()->value();
    }
    if (remember)
    {
        if (history_.size() == 32)
        {
            history_.erase(history_.begin());
        }
        history_.push_back(page_);
    }
    page_ = page;
    const bool library = page == Page::Library;
    const bool home = page == Page::Home;
    UpdateHeader();
    fillSelected_->setEnabled(library && !items_->selectedItems().isEmpty());
    batch_->setVisible(library && items_->selectedItems().size() > 1);
    panes_->setVisible(library);
    home_->setVisible(home);
    extra_->setVisible(!home && !library);
    // 作品数据不变时直接复用已有控件，搜索、手工排序和滚动位置一起保留。
    if (library || home)
    {
        const auto stamp = library_.ActivityStamp();
        const auto* current = std::get_if<std::string>(&stamp);
        auto* sync = pages_.contains(Page::Sync) ? pages_.at(Page::Sync) : nullptr;
        const bool synced = sync && sync->property("changed").toBool();
        if (!current || (!libraryStamp_.empty() && libraryStamp_ != *current) || synced)
        {
            if (synced)
            {
                sync->setProperty("changed", false);
            }
            Refresh("", true);
        }
        if (home && !home_->widget())
        {
            ShowHome();
        }
        if (library)
        {
            items_->verticalScrollBar()->setValue(libraryScroll_);
            (items_->isVisible() ? static_cast<QWidget*>(items_) : search_)
                ->setFocus(Qt::ShortcutFocusReason);
        }
        if (home)
        {
            motion::ShowPage(*home_);
        }
        else
        {
            // 分隔器会自动把子控件加入布局，过渡层挂到两侧的内容上。
            motion::ShowPage(*browser_);
            motion::ShowPage(*details_);
        }
        return;
    }
    if (page == Page::Sync && syncDirty_ && !SyncBusy())
    {
        ForgetPage(page);
        syncDirty_ = false;
    }
    if (!pages_.contains(page))
    {
        auto* view = page == Page::Statistics ? StatisticsPage()
                     : page == Page::Settings ? Preferences()
                                              : CreateSyncPage(*this, library_.File());
        if (!view)
        {
            Back();
            return;
        }
        pages_[page] = view;
        extraPanel_->layout()->addWidget(view);
        if (page == Page::Sync)
        {
            connect(static_cast<QDialog*>(view), &QDialog::finished, this,
                    [this]
                    {
                        Back();
                    });
        }
    }
    for (auto& [key, view] : pages_)
    {
        view->setVisible(page == key);
    }
    motion::ShowPage(*extra_);
}

void LibraryWindow::UpdateHeader()
{
    const bool detail = page_ == Page::Library && !pageGame_.empty();
    const bool browse = page_ == Page::Home || (page_ == Page::Library && !detail);
    back_->setVisible(!detail && (!history_.empty() || page_ != Page::Library));
    search_->setVisible(browse);
    header_->findChild<QWidget*>("addActions")->setVisible(browse);
}

void LibraryWindow::OpenSync(bool selected)
{
    if (SyncBusy())
    {
        Navigate(Page::Sync);
        return;
    }
    std::vector<std::string> ids;
    if (selected)
    {
        for (const auto& row : items_->Selection())
        {
            ids.push_back(row.id);
        }
        if (ids.empty())
        {
            return;
        }
    }
    Navigate(Page::Sync);
    if (selected && page_ == Page::Sync)
    {
        SelectSyncGames(*pages_.at(page_), ids);
    }
}
