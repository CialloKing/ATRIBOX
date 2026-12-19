#include "library_window.hpp"

#include "application/launch.hpp"
#include "artwork.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QVBoxLayout>

namespace
{
using namespace atri;

const auto libraryStyle = R"qss(
    QWidget { font-family: "Microsoft YaHei UI"; font-size: 14px; color: #203652; }
    #window, QListWidget, QScrollArea { background: #f5f8fc; border: none; }
    #header { background: white; border-bottom: 1px solid #e0e9f3; }
    #panel { background: white; border-left: 1px solid #e0e9f3; }
    #brand { font: bold 23px "Segoe UI"; color: #1b3557; }
    #heading { font-size: 22px; font-weight: bold; }
    #title { font-size: 20px; font-weight: bold; }
    #caption { color: #607894; font-size: 13px; }
    #small { color: #607894; font: 12px "Consolas"; }
    #empty { color: #5a7697; font-size: 16px; }
    #link { color: #1e6cc4; border: none; padding: 0 4px; min-height: 26px; }
    #link:hover { background: #ebf4ff; }
    QMenu { background: white; border: 1px solid #dce5f0; padding: 4px; }
    QMenu::item { padding: 7px 18px; }
    QMenu::item:selected { background: #e6f2ff; }
    QLineEdit, QPushButton, QComboBox {
        border: 1px solid #dce5f0; background: white; border-radius: 7px;
        padding: 0 12px; min-height: 34px;
    }
    QLineEdit { selection-background-color: #368ceb; }
    QPushButton:hover, QComboBox:hover, QLineEdit:focus { border-color: #368ceb; }
    QPushButton:focus, QComboBox:focus { border-color: #619fe2; }
    QPushButton:checked, QPushButton:pressed { background: #e1f0ff; color: #1666bf; border-color: #88bdf7; }
    QPushButton#primary { background: #287ee0; border-color: #287ee0; color: white; font-weight: bold; }
    QPushButton#primary:hover { background: #1d6dc9; border-color: #1d6dc9; }
    QPushButton#primary:disabled { background: #edf2f8; border-color: #edf2f8; color: #7287a0; }
    QComboBox QAbstractItemView { background: white; selection-background-color: #e1f0ff; selection-color: #1666bf; }
    QScrollBar:vertical { width: 9px; background: transparent; }
    QScrollBar::handle:vertical { background: #cdd9e8; border-radius: 4px; min-height: 28px; }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
    QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: none; }
)qss";

struct Status
{
    const char* code;
    const char* name;
    const char* color;
};

constexpr Status statuses[] =
{
    Status("unplayed", "未游玩", "#7387a4"),
    Status("wishlist", "想玩", "#9960c4"),
    Status("playing", "游玩中", "#2774d2"),
    Status("completed", "已通关", "#138368"),
    Status("paused", "搁置", "#b67615"),
    Status("dropped", "放弃", "#b8586d")
};

const Status& StatusFor(const QString& code)
{
    for (const auto& entry : statuses)
    {
        if (code == entry.code)
        {
            return entry;
        }
    }
    return statuses[0];
}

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

void PaintCover(QPainter& painter, const QRect& rect, const QPixmap& image)
{
    painter.save();
    QPainterPath crop;
    crop.addRoundedRect(rect, 9, 9);
    painter.setClipPath(crop);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto scaled = rect.size().scaled(image.size(), Qt::KeepAspectRatio);
    QRect source(QPoint(), scaled);
    source.moveCenter(image.rect().center());
    painter.drawPixmap(rect, image, source);
    painter.restore();
}

class GameList : public QListWidget
{
  public:
    GameList()
    {
        setSelectionMode(SingleSelection);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setVerticalScrollMode(ScrollPerPixel);
        setUniformItemSizes(true);
        setMouseTracking(true);
        SetGrid(true);
    }

    void SetGrid(bool enabled)
    {
        setViewMode(enabled ? IconMode : ListMode);
        setMovement(Static);
        setResizeMode(Adjust);
        setWrapping(enabled);
        setFlow(enabled ? LeftToRight : TopToBottom);
        ResizeCells();
        scrollToItem(currentItem());
    }

  private:
    void resizeEvent(QResizeEvent* event) override
    {
        QListWidget::resizeEvent(event);
        ResizeCells();
    }

    void ResizeCells()
    {
        const int width = viewport()->width();
        if (viewMode() == IconMode)
        {
            const int cell = width / std::max(1, width / 166);
            setGridSize(QSize(cell, (cell - 24) * 4 / 3 + 72));
        }
        else
        {
            setGridSize(QSize(width, 80));
        }
    }
};

class GameDelegate : public QStyledItemDelegate
{
  public:
    GameDelegate(GameList* list, const QString& directory)
        : QStyledItemDelegate(list), list_(list), directory_(directory)
    {
    }

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        return list_->gridSize();
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const bool grid = list_->viewMode() == QListView::IconMode;
        const auto rect = option.rect.adjusted(3, 3, -3, -3);
        const auto& status = StatusFor(index.data(Qt::UserRole + 1).toString());
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(selected ? QPen(QColor("#368ceb"), 2) : QPen(Qt::NoPen));
        if (!grid || selected || option.state.testFlag(QStyle::State_MouseOver))
        {
            painter->setBrush(selected ? QColor("#e6f2ff") : QColor(Qt::white));
            painter->drawRoundedRect(rect, 12, 12);
        }

        const auto inner = rect.adjusted(9, 9, -9, -9);
        const auto art = grid ? inner.adjusted(0, 0, 0, -48) : QRect(inner.topLeft(), QSize(42, 56));
        PaintCover(*painter, art, Cover(directory_, index.data(Qt::UserRole).toString()));
        const int x = grid ? inner.left() : art.right() + 16;
        const int y = grid ? art.bottom() + 6 : inner.top() + 4;
        const int width = inner.right() - x + 1;
        QFont font = option.font;
        font.setBold(true);
        painter->setFont(font);
        painter->setPen(QColor("#1d3452"));
        painter->drawText(QRect(x, y, width, 22), Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data().toString(), Qt::ElideRight, width));
        font.setBold(false);
        font.setPixelSize(12);
        painter->setFont(font);
        painter->setPen(QColor(status.color));
        painter->drawText(QRect(x, y + 24, 65, 18), Qt::AlignVCenter, QString("●  ") + status.name);
        painter->setPen(QColor("#607894"));
        painter->drawText(QRect(x + 66, y + 24, width - 66, 18), Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data(Qt::UserRole + 2).toString(),
                                                            Qt::ElideRight, width - 66));
        painter->restore();
    }

  private:
    GameList* list_;
    QString directory_;
};
} // namespace

LibraryWindow::LibraryWindow(const std::filesystem::path& directory)
    : library_(directory / "atri.db"), directory_(QString::fromStdWString(directory.wstring()))
{
    setWindowTitle("AtriBox");
    setObjectName("window");
    setMinimumSize(832, 536);
    resize(1160, 756);
    setStyleSheet(libraryStyle);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(Header());
    auto* body = new QHBoxLayout;
    body->setSpacing(0);
    body->addWidget(Browser(), 1);
    details_ = Details();
    body->addWidget(details_);
    layout->addLayout(body, 1);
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
    row->addWidget(Label("AtriBox", "brand"));
    row->addSpacing(28);
    search_ = new QLineEdit;
    search_->setPlaceholderText("搜索作品标题    Ctrl+F");
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(400);
    search_->setAccessibleName("搜索作品标题");
    row->addWidget(search_, 2);
    row->addStretch(1);
    auto* reload = Button("刷新");
    reload->setShortcut(QKeySequence::Refresh);
    reload->setToolTip("重新读取游戏库 (F5)");
    row->addWidget(reload);
    auto* add = Button("＋ 添加作品", "primary");
    add->setShortcut(QKeySequence::New);
    row->addWidget(add);
    connect(add, &QPushButton::clicked, this,
            [this]()
            {
                EditGame(Action::Add);
            });
    connect(reload, &QPushButton::clicked, this,
            [this]()
            {
                Refresh();
            });
    connect(new QShortcut(QKeySequence::Find, this), &QShortcut::activated, search_,
            [this]()
            {
                search_->setFocus();
                search_->selectAll();
            });
    connect(search_, &QLineEdit::textChanged, this,
            [this]()
            {
                Refresh();
            });
    return header;
}

void LibraryWindow::AddStatuses(QComboBox& box)
{
    for (const auto& status : statuses)
    {
        box.addItem(status.name, status.code);
    }
}

QWidget* LibraryWindow::Browser()
{
    auto* browser = new QWidget;
    auto* layout = new QVBoxLayout(browser);
    layout->setContentsMargins(16, 20, 16, 14);
    layout->setSpacing(12);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(10, 0, 10, 0);
    row->addWidget(Label("游戏库", "heading"));
    count_ = Label("");
    row->addWidget(count_);
    row->addStretch();
    filter_ = new QComboBox;
    filter_->setAccessibleName("游玩状态筛选");
    filter_->addItem("全部状态");
    AddStatuses(*filter_);
    row->addWidget(filter_);
    row->addSpacing(6);
    auto* grid = Button("封面");
    auto* list = Button("列表");
    auto* views = new QButtonGroup(browser);
    views->addButton(grid);
    views->addButton(list);
    for (auto* view : views->buttons())
    {
        view->setCheckable(true);
        row->addWidget(view);
    }
    grid->setChecked(true);
    layout->addLayout(row);

    auto* games = new GameList;
    items_ = games;
    games->setAccessibleName("作品");
    games->setItemDelegate(new GameDelegate(games, directory_));
    layout->addWidget(games, 1);
    empty_ = new QWidget;
    auto* welcome = new QVBoxLayout(empty_);
    welcome->setSpacing(18);
    welcome->addStretch(2);
    auto* book = new QLabel;
    book->setPixmap(BrandIcon().pixmap(QSize(72, 72), devicePixelRatioF()));
    welcome->addWidget(book, 0, Qt::AlignCenter);
    emptyMessage_ = Label("", "empty");
    emptyMessage_->setAlignment(Qt::AlignCenter);
    welcome->addWidget(emptyMessage_);
    emptyAction_ = Button("", "primary");
    welcome->addWidget(emptyAction_, 0, Qt::AlignCenter);
    welcome->addStretch(3);
    connect(emptyAction_, &QPushButton::clicked, this,
            [this]()
            {
                if (search_->text().isEmpty() && filter_->currentIndex() == 0)
                {
                    EditGame(Action::Add);
                }
                else
                {
                    ClearFilters();
                    Refresh();
                }
            });
    layout->addWidget(empty_, 1);
    connect(grid, &QPushButton::toggled, games, &GameList::SetGrid);
    connect(filter_, &QComboBox::currentIndexChanged, this,
            [this]()
            {
                Refresh();
            });
    connect(games, &QListWidget::currentRowChanged, this, &LibraryWindow::ShowDetails);
    connect(games, &QListWidget::itemActivated, this, &LibraryWindow::StartGame);
    auto* preview = new QShortcut(QKeySequence(Qt::Key_Space), games);
    preview->setContext(Qt::WidgetShortcut);
    connect(preview, &QShortcut::activated, this, &LibraryWindow::PreviewCover);
    return browser;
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
    actions->addWidget(Label("作品详情"));
    actions->addStretch();
    auto* edit = Button("编辑", "link");
    auto* more = Button("•••", "link");
    more->setAccessibleName("更多作品操作");
    actions->addWidget(edit);
    auto* cover = Button("换封面", "link");
    actions->addWidget(cover);
    connect(cover, &QPushButton::clicked, this, &LibraryWindow::ChooseCover);
    actions->addWidget(more);
    layout->addLayout(actions);
    auto* menu = new QMenu(panel);
    menu->addAction("预览封面", this, &LibraryWindow::PreviewCover);
    menu->addAction("更换封面…", this, &LibraryWindow::ChooseCover);
    menu->addAction("编辑作品", this,
                    [this]()
                    {
                        EditGame(Action::Edit);
                    });
    menu->addAction("关联程序", this,
                    [this]()
                    {
                        EditGame(Action::Install);
                    });
    menu->addSeparator();
    menu->addAction("移出游戏库…", this, &LibraryWindow::RemoveGame);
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
    status_ = Label("");
    layout->addWidget(status_);
    layout->addSpacing(11);
    auto* plans = new QHBoxLayout;
    plans->addWidget(Label("启动方案"));
    plans->addStretch();
    auto* install = Button("＋ 关联程序", "link");
    plans->addWidget(install);
    layout->addLayout(plans);
    connect(install, &QPushButton::clicked, this,
            [this]()
            {
                EditGame(Action::Install);
            });
    programs_ = new QComboBox;
    programs_->setObjectName("installations");
    programs_->setAccessibleName("安装实例");
    programs_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(programs_);
    path_ = Label("");
    path_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(path_);
    launch_ = Button("启动游戏", "primary");
    launch_->setFixedHeight(42);
    layout->addWidget(launch_);
    layout->addSpacing(12);
    added_ = Label("");
    layout->addWidget(added_);
    identity_ = Label("", "small");
    identity_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    identity_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    identity_->setToolTip("作品 ID");
    layout->addWidget(identity_);
    layout->addStretch();
    connect(programs_, &QComboBox::currentIndexChanged, this, &LibraryWindow::ShowProgram);
    connect(launch_, &QPushButton::clicked, this, &LibraryWindow::StartGame);
    return scroll;
}

const Game* LibraryWindow::Current() const
{
    const int row = items_->currentRow();
    return row >= 0 && row < static_cast<int>(games_.size()) ? &games_[row] : nullptr;
}

void LibraryWindow::ClearFilters()
{
    const QSignalBlocker blockSearch(search_);
    const QSignalBlocker blockFilter(filter_);
    search_->clear();
    filter_->setCurrentIndex(0);
}

void LibraryWindow::Refresh(const std::string& selectId)
{
    const auto id = selectId.empty() && Current() ? Current()->id : selectId;
    auto result =
        library_.List(search_->text().toStdString(), filter_->currentData().toString().toStdString());
    if (const auto* error = std::get_if<Error>(&result))
    {
        // 刷新失败后不能继续操作上一次读到的安装实例。
        games_.clear();
        items_->clear();
        details_->hide();
        items_->hide();
        count_->clear();
        empty_->show();
        emptyMessage_->setText("无法读取游戏库，请检查档案后刷新");
        emptyAction_->hide();
        Report(*error);
        return;
    }
    int selected = 0;
    {
        // 视图和数据按行对应，重建时不让中间选择触发详情更新。
        const QSignalBlocker block(items_);
        items_->clear();
        games_ = std::get<Games>(std::move(result));
        for (const auto& game : games_)
        {
            if (game.id == id)
            {
                selected = items_->count();
            }
            auto* item = new QListWidgetItem(Text(game.title), items_);
            item->setToolTip(Qt::convertFromPlainText(Text(game.title)));
            item->setData(Qt::UserRole, Text(game.id));
            item->setData(Qt::UserRole + 1, Text(game.status));
            item->setData(Qt::UserRole + 2, game.editions.size() == 1
                                                ? Text(game.editions.front().name)
                                                : QString("%1 个版本").arg(game.editions.size()));
        }
        items_->setCurrentRow(selected);
    }
    count_->setText(QString("%1 部作品").arg(items_->count()));
    items_->setVisible(!games_.empty());
    empty_->setVisible(games_.empty());
    const bool filtered = !search_->text().isEmpty() || filter_->currentIndex() != 0;
    emptyMessage_->setText(filtered ? "没有符合条件的作品" : "从喜欢的作品开始，稍后也可以关联游戏程序");
    emptyAction_->setText(filtered ? "清除筛选" : "添加第一部作品");
    emptyAction_->show();
    ShowDetails();
}

void LibraryWindow::ShowDetails()
{
    const auto* game = Current();
    details_->setVisible(game != nullptr);
    if (!game)
    {
        return;
    }
    const auto title = Text(game->title);
    title_->setToolTip(Qt::convertFromPlainText(title));
    title_->setText(title_->fontMetrics().elidedText(title, Qt::ElideRight, 256));
    const auto& status = StatusFor(Text(game->status));
    status_->setText(QString("●  ") + status.name);
    status_->setStyleSheet(QString("color: %1;").arg(status.color));
    identity_->setText(Text(game->id));
    const auto date = QDateTime::fromString(Text(game->created_at), Qt::ISODateWithMs).toLocalTime();
    added_->setText("添加于  " + date.toString("yyyy-MM-dd"));
    QPixmap banner(art_->size() * devicePixelRatioF());
    banner.setDevicePixelRatio(devicePixelRatioF());
    banner.fill(Qt::transparent);
    QPainter painter(&banner);
    painter.setRenderHint(QPainter::Antialiasing);
    PaintCover(painter, art_->rect(), Cover(directory_, Text(game->id)));
    painter.end();
    art_->setPixmap(banner);

    const auto previous = programs_->currentData();
    {
        const QSignalBlocker block(programs_);
        programs_->clear();
        programs_->setPlaceholderText(QString());
        for (const auto& edition : game->editions)
        {
            for (const auto& installation : edition.installations)
            {
                const auto path = Text(installation.executable);
                programs_->addItem(Text(edition.name) + "  ·  " + QFileInfo(path).fileName(),
                                   Text(installation.id));
                programs_->setItemData(programs_->count() - 1, path, Qt::ToolTipRole);
            }
        }
        if (programs_->count() == 0)
        {
            const auto name = game->editions.empty() ? QString() : Text(game->editions.front().name);
            programs_->addItem(name + "  ·  未安装");
        }
        else if (programs_->count() > 1)
        {
            programs_->setPlaceholderText("请选择安装实例");
            programs_->setCurrentIndex(programs_->findData(previous));
        }
    }
    ShowProgram();
}

void LibraryWindow::ShowProgram()
{
    const auto path = programs_->currentData(Qt::ToolTipRole).toString();
    path_->setToolTip(Qt::convertFromPlainText(path));
    path_->setText(path_->fontMetrics().elidedText(path, Qt::ElideMiddle, 256));
    path_->setVisible(!path.isEmpty());
    programs_->setEnabled(programs_->count() > 1);
    launch_->setEnabled(!path.isEmpty());
}

void LibraryWindow::ChooseCover()
{
    const auto* game = Current();
    if (!game)
    {
        return;
    }
    const auto source =
        QFileDialog::getOpenFileName(this, "更换封面", QString(), "图片 (*.png *.jpg *.jpeg)");
    if (source.isEmpty())
    {
        return;
    }
    const auto current = library_.Show(game->id, game->revision);
    if (const auto* error = std::get_if<Error>(&current))
    {
        Report(*error);
        Refresh();
        return;
    }
    if (!SaveCover(directory_, Text(game->id), source))
    {
        QMessageBox::warning(this, "无法更换封面", "请检查图片格式、大小和档案目录的写入权限。");
        return;
    }
    items_->viewport()->update();
    ShowDetails();
}

void LibraryWindow::PreviewCover()
{
    const auto* game = Current();
    if (!game)
    {
        return;
    }
    QDialog preview(this);
    preview.setWindowTitle(Text(game->title));
    auto* layout = new QVBoxLayout(&preview);
    auto* image = new QLabel;
    const auto cover = Cover(directory_, Text(game->id));
    image->setPixmap(cover.scaled(size() * 0.8, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    layout->addWidget(image);
    preview.exec();
}

void LibraryWindow::Report(const Error& error)
{
    QMessageBox::warning(this, Text(error.code), Text(error.message));
}

void LibraryWindow::StartGame()
{
    const auto* game = Current();
    if (!game || !launch_->isEnabled())
    {
        return;
    }
    LaunchRequest request;
    request.installation_id = programs_->currentData().toString().toStdString();
    request.expected_revision = game->revision;
    request.preview = true;
    auto result = Launch(library_, game->id, request);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
        Refresh();
        return;
    }
    const auto plan = std::get<LaunchInfo>(result);
    QMessageBox prompt(QMessageBox::Question, "确认启动", "启动「" + Text(game->title) + "」？",
                       QMessageBox::NoButton, this);
    prompt.setTextFormat(Qt::PlainText);
    prompt.setInformativeText(Text(plan.edition) + "\n" + Text(plan.installation.executable) +
                              "\n\n工作目录\n" + Text(plan.working_directory));
    auto* start = prompt.addButton("启动", QMessageBox::AcceptRole);
    prompt.setDefaultButton(prompt.addButton("取消", QMessageBox::RejectRole));
    prompt.exec();
    if (prompt.clickedButton() == start)
    {
        request.preview = false;
        request.confirmed = true;
        result = Launch(library_, plan.game_id, request);
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            Refresh();
        }
    }
}
