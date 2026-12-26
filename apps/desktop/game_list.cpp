#include "game_list.hpp"
#include "motion.hpp"

#include "application/sync.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "history.hpp"
#include "sync.hpp"
#include "theme.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmapCache>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <unordered_set>

namespace
{
auto Statuses()
{
    // clang-format off
    const std::array<Status, 6> statuses =
    {
        Status("unplayed", Ui("未游玩", "Unplayed", "未プレイ"), "#7387a4"),
        Status("wishlist", Ui("想玩", "Wishlist", "欲しい"), "#9960c4"),
        Status("playing", Ui("游玩中", "Playing", "プレイ中"), "#2774d2"),
        Status("completed", Ui("已通关", "Completed", "クリア済"), "#138368"),
        Status("paused", Ui("搁置", "Paused", "保留"), "#b67615"),
        Status("dropped", Ui("放弃", "Dropped", "中止"), "#b8586d")
    };
    // clang-format on
    return statuses;
}

enum DataRole
{
    GameId = Qt::UserRole,
    PlayStatus,
    EditionName,
    PlayTime,
    Favorite,
    SyncState,
    MoreInfo,
    Recent
};

QRect ItemContents(const QRect& cell)
{
    return cell.adjusted(12, 12, -12, -12);
}

QRect ListCover(const QRect& inner)
{
    return QRect(inner.topLeft(), QSize(inner.height() * 3 / 4, inner.height()));
}

class CardButton final : public QPushButton
{
  public:
    using QPushButton::QPushButton;

  protected:
    void mousePressEvent(QMouseEvent* event) override
    {
        // 指针停在快捷按钮时按下 Ctrl 或 Shift，仍把点击交给列表处理多选。
        if (event->modifiers() != Qt::NoModifier)
        {
            event->ignore();
            return;
        }
        QPushButton::mousePressEvent(event);
    }

    void paintEvent(QPaintEvent* event) override
    {
        QPushButton::paintEvent(event);
        if (!icon().isNull())
        {
            return;
        }
        // 系统字体不一定带播放符号，按钮背景和状态仍交给主题。
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(palette().buttonText());
        painter.setPen(Qt::NoPen);
        painter.drawPolygon(QPolygon() << QPoint(11, 8) << QPoint(22, 15) << QPoint(11, 22));
    }
};

class GameDelegate : public QStyledItemDelegate
{
  public:
    GameDelegate(GameList* list, const QString& directory)
        : QStyledItemDelegate(list), list_(list), directory_(directory)
    {
        connect(list->model(), &QAbstractItemModel::modelAboutToBeReset, this,
                [this]
                {
                    pending_.clear();
                    ++generation_;
                });
    }

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        return list_->gridSize();
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        const bool grid = list_->viewMode() == QListView::IconMode;
        const auto rect = option.rect.adjusted(3, 3, -3, -3);
        const auto& status = StatusFor(index.data(PlayStatus).toString());
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        const bool focus = option.state.testFlag(QStyle::State_HasFocus);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(selected ? QPen(option.palette.color(QPalette::Accent), 2) : QPen(Qt::NoPen));
        auto background = option.palette.window().color();
        if (!grid || selected || option.state.testFlag(QStyle::State_MouseOver))
        {
            background = selected ? option.palette.alternateBase().color() : option.palette.base().color();
            painter->setBrush(background);
            painter->drawRoundedRect(rect, 12, 12);
        }

        if (focus)
        {
            // Ctrl 移动时焦点与选择可以分离，两者必须能独立辨认。
            painter->setPen(QPen(option.palette.text().color(), 2, Qt::DashLine));
            painter->setBrush(Qt::NoBrush);
            painter->drawRoundedRect(rect.adjusted(4, 4, -4, -4), 9, 9);
        }
        const auto inner = ItemContents(option.rect);
        const bool compact = list_->Compact();
        const bool minimal = grid && list_->CaptionHeight() == 26;
        const bool detailed = grid && list_->CaptionHeight() > 48;
        const auto sync = !grid || detailed ? index.data(SyncState).toString() : QString();
        const int extra = sync.isEmpty() || compact ? 0 : 18;
        const int lift = grid ? list_->HoverInset(index) : 0;
        // 只扩大图片的绘制范围，标题、快捷按钮、命中区域和缩略图缓存键保持稳定。
        const auto bounds =
            grid ? inner.adjusted(0, 0, 0, -list_->CaptionHeight() - extra) : ListCover(inner);
        const auto art = bounds.adjusted(-lift, -lift * 2, lift, 0);
        if (!compact)
        {
            const auto pixels = bounds.size() * painter->device()->devicePixelRatioF();
            const bool small = pixels.boundedTo(ThumbnailSize) == pixels;
            const auto key = CoverKey(directory_, index.data(GameId).toString(), small);
            QPixmap cover;
            if (QPixmapCache::find(key, &cover))
            {
                PaintCover(*painter, art, cover, list_->ArtworkOpacity(index.row()));
            }
            else
            {
                painter->setBrush(option.palette.alternateBase());
                painter->setPen(Qt::NoPen);
                painter->drawRoundedRect(art, 9, 9);
                Queue(index.row(), small);
            }
        }
        if (grid && !minimal && index.data(Favorite).toBool())
        {
            const QRect badge(art.right() - 32, art.top() + 6, 26, 26);
            painter->setBrush(option.palette.color(QPalette::Accent));
            painter->setPen(Qt::NoPen);
            painter->drawEllipse(badge);
            painter->setPen(option.palette.highlightedText().color());
            painter->drawText(badge, Qt::AlignCenter, "★");
        }
        const int x = grid || compact ? inner.left() : art.right() + 16;
        const int y =
            grid ? art.bottom() + 6 : inner.top() + (inner.height() - (compact ? 22 : 42 + extra)) / 2;
        const int width = inner.right() - x + 1;
        QFont font = option.font;
        font.setBold(true);
        painter->setFont(font);
        painter->setPen(option.palette.text().color());
        painter->drawText(QRect(x, y, width, 22), Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data().toString(), Qt::ElideRight, width));
        if (compact || minimal)
        {
            painter->restore();
            return;
        }
        font.setBold(false);
        font.setPixelSize(12);
        painter->setFont(font);
        if (detailed)
        {
            painter->setPen(option.palette.text().color());
            int line = y + 43;
            for (const auto role : {MoreInfo, Recent})
            {
                painter->drawText(
                    QRect(x, line, width, 18), Qt::AlignVCenter,
                    painter->fontMetrics().elidedText(index.data(role).toString(), Qt::ElideRight, width));
                line += 18;
            }
        }
        if (!sync.isEmpty())
        {
            painter->setPen(option.palette.text().color());
            painter->drawText(QRect(x, y + (detailed ? 79 : 43), width, 18), Qt::AlignVCenter,
                              painter->fontMetrics().elidedText(sync, Qt::ElideRight, width));
        }
        const auto time = history::Duration(index.data(PlayTime).toLongLong());
        const auto info = grid ? time : time + "  ·  " + index.data(EditionName).toString();
        const auto label = QString("●  ") + status.name;
        const auto metrics = painter->fontMetrics();
        const int available = qMax(0, width - metrics.horizontalAdvance(time) - 6);
        const int statusWidth = qMin(metrics.horizontalAdvance(label), available);
        painter->setPen(ReadableColor(QColor(status.color), background));
        painter->drawText(QRect(x, y + 24, statusWidth, 18), Qt::AlignVCenter,
                          metrics.elidedText(label, Qt::ElideRight, statusWidth));
        painter->setPen(option.palette.color(QPalette::PlaceholderText));
        const int offset = statusWidth + 6;
        painter->drawText(QRect(x + offset, y + 24, width - offset, 18),
                          Qt::AlignVCenter | (grid ? Qt::AlignRight : Qt::AlignLeft),
                          metrics.elidedText(info, Qt::ElideRight, width - offset));
        painter->restore();
    }

  private:
    void Queue(int row, bool small) const
    {
        if (active_.contains(row))
        {
            return;
        }
        pending_.insert(row, small);
        if (!scheduled_)
        {
            scheduled_ = true;
            QTimer::singleShot(0, this,
                               [this]
                               {
                                   scheduled_ = false;
                                   Pump();
                               });
        }
    }

    void Pump() const
    {
        if (!list_->isVisible() || list_->Compact())
        {
            pending_.clear();
            return;
        }
        // 只给当前可见项和相邻一行分派解码。滚动后未开始的任务直接丢弃，已完成的数据按模型代次复核。
        const auto viewport = list_->viewport()->rect();
        const int height = list_->gridSize().height();
        const auto nearby = viewport.adjusted(0, -height, 0, height);
        // 连续拖动滚动条时，解码线程可能一直繁忙，不能等线程空闲后再清理队列。
        pending_.removeIf(
            [&](auto it)
            {
                return !nearby.intersects(list_->visualRect(list_->model()->index(it.key(), 0)));
            });
        while (active_.size() < 3 && !pending_.isEmpty())
        {
            // 可见作品优先于预取项，避免反向滚动时先补上一屏。
            auto next = pending_.begin();
            for (auto it = next; it != pending_.end(); ++it)
            {
                if (viewport.intersects(list_->visualRect(list_->model()->index(it.key(), 0))))
                {
                    next = it;
                    break;
                }
            }
            const int row = next.key();
            const bool small = next.value();
            pending_.erase(next);
            const auto index = list_->model()->index(row, 0);
            const auto cell = list_->visualRect(index);
            if (!index.isValid() || !cell.intersects(nearby) || active_.contains(row))
            {
                continue;
            }
            const auto id = index.data(GameId).toString();
            const auto key = CoverKey(directory_, id, small);
            QPixmap cached;
            if (QPixmapCache::find(key, &cached))
            {
                continue;
            }
            if (viewport.intersects(cell) && QPixmapCache::cacheLimit() > 12 * 1024)
            {
                const int columns =
                    list_->viewMode() == QListView::IconMode
                        ? std::max(1, viewport.width() / std::max(1, list_->gridSize().width()))
                        : 1;
                for (const int neighbor : {row - columns, row + columns})
                {
                    if (neighbor >= 0 && neighbor < list_->count() && !active_.contains(neighbor) &&
                        !viewport.intersects(list_->visualRect(list_->model()->index(neighbor, 0))))
                    {
                        pending_.insert(neighbor, small);
                    }
                }
            }
            active_.insert(row);
            RunAsync(
                *list_,
                [directory = directory_, id, small]
                {
                    return CoverImage(directory, id, small);
                },
                [this, key, row, generation = generation_, cache = CoverGeneration(), id](QImage image)
                {
                    active_.remove(row);
                    const auto index = list_->model()->index(row, 0);
                    const auto cell = list_->visualRect(index);
                    if (generation == generation_ && cache == CoverGeneration() && index.isValid() &&
                        index.data(GameId).toString() == id && list_->isVisible() && !list_->Compact())
                    {
                        const int margin = list_->gridSize().height();
                        if (cell.intersects(list_->viewport()->rect().adjusted(0, -margin, 0, margin)))
                        {
                            QPixmapCache::insert(key, QPixmap::fromImage(std::move(image)));
                        }
                    }
                    if (cell.intersects(list_->viewport()->rect()))
                    {
                        list_->viewport()->update(cell);
                    }
                    Pump();
                });
        }
    }

    GameList* list_;
    QString directory_;
    mutable QMap<int, bool> pending_;
    mutable QSet<int> active_;
    mutable bool scheduled_ = false;
    unsigned generation_ = 0;
};
} // namespace

Status StatusFor(const QString& code)
{
    const auto statuses = Statuses();
    for (const auto& entry : statuses)
    {
        if (code == entry.code)
        {
            return entry;
        }
    }
    return statuses[0];
}

void AddStatuses(QComboBox& box)
{
    for (const auto& status : Statuses())
    {
        box.addItem(status.name, status.code);
    }
}

void OrderedList::EnableOrder(Move move)
{
    move_ = std::move(move);
    source_ = QModelIndex();
    dragging_ = false;
    viewport()->unsetCursor();
}

void OrderedList::mousePressEvent(QMouseEvent* event)
{
    pressed_ = event->position().toPoint();
    source_ = indexAt(pressed_);
    dragging_ = false;
    QListWidget::mousePressEvent(event);
}

void OrderedList::mouseMoveEvent(QMouseEvent* event)
{
    const auto point = event->position().toPoint();
    if (move_ && selectedItems().size() <= 1 && event->buttons().testFlag(Qt::LeftButton) &&
        source_.isValid() && source_.flags().testFlag(Qt::ItemIsDragEnabled) &&
        (dragging_ || (point - pressed_).manhattanLength() >= QApplication::startDragDistance()))
    {
        dragging_ = true;
        viewport()->setCursor(Qt::ClosedHandCursor);
        if (point.y() < 18 || point.y() > viewport()->height() - 18)
        {
            auto* bar = verticalScrollBar();
            bar->setValue(bar->value() + (point.y() < 18 ? -1 : 1) * bar->singleStep());
        }
        return;
    }
    QListWidget::mouseMoveEvent(event);
}

void OrderedList::mouseReleaseEvent(QMouseEvent* event)
{
    if (!dragging_ || event->button() != Qt::LeftButton)
    {
        QListWidget::mouseReleaseEvent(event);
        return;
    }
    dragging_ = false;
    viewport()->unsetCursor();
    setState(NoState);
    const auto point = event->position().toPoint();
    if (!source_.isValid() || !viewport()->rect().contains(point))
    {
        return;
    }
    // 只提交源和目标 ID，刷新后仍以数据库顺序建立行与作品的对应。
    auto* target = itemAt(point);
    if (target)
    {
        const auto center = visualItemRect(target).center();
        if (!target->flags().testFlag(Qt::ItemIsDragEnabled) ||
            (viewMode() == IconMode ? point.x() > center.x() : point.y() > center.y()))
        {
            target = item(row(target) + 1);
        }
    }
    const auto source = source_.data(Qt::UserRole).toString().toStdString();
    const auto before = target ? target->data(Qt::UserRole).toString().toStdString() : "";
    if (move_ && !source.empty() && source != before)
    {
        move_(source, before);
    }
}

GameList::GameList(const QString& directory, QSettings& settings) : settings_(settings)
{
    file_ = FilePath(directory + "/atri.db");
    setObjectName("libraryGames");
    setAccessibleName(Ui("作品", "Games", "作品"));
    setItemDelegate(new GameDelegate(this, directory));
    setSelectionMode(ExtendedSelection);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(ScrollPerPixel);
    setUniformItemSizes(true);
    setMouseTracking(true);
}

void GameList::QuickActions(QPushButton* play, QPushButton* favorite, QMenu* menu)
{
    // 所有卡片共用这一组按钮。滚动、换视图或重建列表时不让按钮落到另一部作品上。
    quick_ = new QWidget(viewport());
    quick_->setObjectName("cardTools");
    quick_->hide();
    auto* row = new QHBoxLayout(quick_);
    row->setSpacing(3);
    row->setContentsMargins(0, 0, 0, 0);
    const auto button = [row](const QString& icon, const QString& label)
    {
        auto* tool = new CardButton(icon);
        tool->setFixedSize(30, 30);
        tool->setAccessibleName(label);
        tool->setToolTip(label);
        tool->setCursor(Qt::PointingHandCursor);
        // 键盘使用详情按钮和命令面板，悬停不能改变 Tab 顺序。
        tool->setFocusPolicy(Qt::NoFocus);
        row->addWidget(tool);
        return tool;
    };
    auto* start =
        button(QString(), Ui("启动或选择程序", "Play or choose program", "起動またはプログラム選択"));
    start->setObjectName("quickPlay");
    star_ = button({}, Ui("切换收藏", "Toggle favorite", "お気に入りを切り替え"));
    auto* more = button({}, Ui("更多作品操作", "More actions", "その他の操作"));
    more->setIcon(Symbol(Glyph::More));
    quick_->setFixedSize(row->sizeHint());
    const auto select = [this]
    {
        if (!hovered_.isValid() || !quick_->isVisible() || selectedItems().size() > 1)
        {
            return false;
        }
        const auto target = hovered_;
        anchor_ = target;
        if (currentIndex() != target || !CanActivate())
        {
            setCurrentIndex(target);
        }
        return target.isValid() && currentIndex() == target && CanActivate();
    };
    connect(start, &QPushButton::clicked, this,
            [select, play]
            {
                if (select())
                {
                    play->click();
                }
            });
    connect(star_, &QPushButton::clicked, this,
            [select, favorite]
            {
                if (select())
                {
                    favorite->click();
                }
            });
    connect(more, &QPushButton::clicked, this,
            [select, more, menu]
            {
                if (select())
                {
                    menu->popup(more->mapToGlobal(more->rect().bottomLeft()));
                }
            });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, quick_, &QWidget::hide);
    connect(model(), &QAbstractItemModel::modelAboutToBeReset, quick_, &QWidget::hide);
    connect(this, &QListWidget::itemSelectionChanged, quick_, &QWidget::hide);
}

bool GameList::Compact() const
{
    return view_ == "split";
}

qreal GameList::ArtworkOpacity(int row)
{
    // 只在刷新后首次展示该行时核对程序，滚动、悬停和选择重绘复用结果。
    auto& opacity = opacities_.at(row);
    if (!opacity)
    {
        opacity = CoverOpacity(games_.at(row));
    }
    return opacity;
}

void GameList::SetLayout(const QString& view)
{
    view_ = view;
    density_ = settings_.value("cards/density", 1).toInt();
    const bool enabled = view == "covers";
    const auto value = settings_.value(view + "/extent", enabled ? 166 : 80).toInt();
    extent_ = enabled ? std::clamp(value, 128, 292) : std::clamp(value, 76, 144);
    setViewMode(enabled ? IconMode : ListMode);
    setMovement(Static);
    setDragEnabled(false);
    setAcceptDrops(false);
    setResizeMode(Adjust);
    setWrapping(enabled);
    setFlow(enabled ? LeftToRight : TopToBottom);
    ResizeCells();
    scrollToItem(currentItem());
}

void GameList::resizeEvent(QResizeEvent* event)
{
    QListWidget::resizeEvent(event);
    ResizeCells();
}

bool GameList::OpenOnClick() const
{
    return !pressedMultiple_ && viewMode() == IconMode &&
           QApplication::keyboardModifiers() == Qt::NoModifier &&
           settings_.value("cards/singleClick", true).toBool();
}

int GameList::CaptionHeight() const
{
    return density_ == 0 ? 26 : density_ == 2 ? 84 : 48;
}

void GameList::ResizeCells()
{
    if (quick_)
    {
        quick_->hide();
    }
    if (viewMode() == IconMode)
    {
        // QListView 横向换行时会预留滚动条，并以最右像素为界。
        // 按同一边界平分宽度，避免滚动条显隐反过来改变每行的作品数。
        const auto area = maximumViewportSize();
        const auto* bar = verticalScrollBar();
        const int gutter = style()->pixelMetric(QStyle::PM_ScrollView_ScrollBarOverlap, nullptr, bar)
                               ? 0
                               : style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, bar);
        const int width = std::max(1, area.width() - gutter - 1);
        // 窄窗口只剩一列时，不能为填满横向空白把标题挤到可视区以外。
        const int padding = 24 + CaptionHeight();
        const int visible = std::max(128, 24 + (area.height() - padding) * 3 / 4);
        const int columns = std::max(1, width / extent_);
        const int cell = std::min(visible, width / columns);
        setGridSize(QSize(cell, (cell - 24) * 4 / 3 + padding));
    }
    else
    {
        setGridSize(QSize(viewport()->width(), Compact() ? 48 : extent_));
    }
}

void GameList::wheelEvent(QWheelEvent* event)
{
    if (Compact() || !event->modifiers().testFlag(Qt::ControlModifier))
    {
        QListWidget::wheelEvent(event);
        return;
    }
    const int delta = event->angleDelta().y();
    extent_ = viewMode() == IconMode ? std::clamp(extent_ + delta / 6, 128, 292)
                                     : std::clamp(extent_ + delta / 15, 76, 144);
    settings_.setValue(view_ + "/extent", extent_);
    ResizeCells();
    scrollToItem(currentItem());
    event->accept();
}

int GameList::HoverInset(const QModelIndex& index) const
{
    return index == hovered_ ? qRound(4 * lift_) : 0;
}

bool GameList::viewportEvent(QEvent* event)
{
    const auto repaintCover = [this](double value)
    {
        lift_ = value;
        if (hovered_.isValid())
        {
            viewport()->update(visualRect(hovered_));
        }
    };
    if (quick_ && (event->type() == QEvent::Leave || event->type() == QEvent::MouseButtonPress))
    {
        quick_->hide();
        motion::Animate(*this, 160, lift_, 0, repaintCover);
    }
    if (quick_ && event->type() == QEvent::MouseMove && viewMode() == IconMode)
    {
        const auto* mouse = static_cast<QMouseEvent*>(event);
        const auto target = indexAt(mouse->position().toPoint());
        const bool changed = hovered_ != target;
        if (changed)
        {
            repaintCover(0);
            hovered_ = target;
        }
        const auto ranges = selectionModel()->selection();
        if (hovered_.isValid() && mouse->buttons() == Qt::NoButton && mouse->modifiers() == Qt::NoModifier &&
            (ranges.isEmpty() || (ranges.size() == 1 && ranges.front().height() == 1)))
        {
            if (changed || quick_->isHidden())
            {
                motion::Animate(*this, 160, lift_, 1, repaintCover);
            }
            const auto inner = ItemContents(visualRect(hovered_));
            const bool saved = hovered_.data(Favorite).toBool();
            if (star_->icon().isNull() || star_->property("saved").toBool() != saved)
            {
                star_->setIcon(Symbol(saved ? Glyph::Saved : Glyph::Star));
                star_->setProperty("saved", saved);
            }
            const int extra = density_ == 2 && hovered_.data(SyncState).isValid() ? 18 : 0;
            quick_->move(inner.x() + (inner.width() - quick_->width()) / 2,
                         inner.bottom() - CaptionHeight() - 6 - extra - quick_->height());
            quick_->show();
        }
        else
        {
            if (changed || !quick_->isHidden())
            {
                motion::Animate(*this, 160, lift_, 0, repaintCover);
            }
            quick_->hide();
        }
    }
    if (event->type() == QEvent::ToolTip)
    {
        const auto* help = static_cast<QHelpEvent*>(event);
        const auto* hovered = itemAt(help->pos());
        if (hovered)
        {
            // 只为指针所在的作品拼接提示，避免在搜索和刷新时转换整库富文本。
            QStringList lines{hovered->text() + "  ·  " +
                              history::Duration(hovered->data(PlayTime).toLongLong())};
            if (hovered->data(SyncState).isValid())
            {
                const auto states =
                    atri::Sync(file_).Status("", hovered->data(GameId).toString().toStdString());
                if (const auto* rows = std::get_if<atri::Sync::Json>(&states))
                {
                    for (const auto& row : *rows)
                    {
                        lines << QString(Ui("%1 · %2   时间 %3   存档 %4", "%1 · %2   Time %3   Saves %4",
                                            "%1 · %2   時間 %3   セーブ %4"))
                                     .arg(QString::fromStdString(row.at("remote")),
                                          QString::fromStdString(row.at("edition")),
                                          SyncLabel(row.at("sessions").at("state")),
                                          SyncLabel(row.at("saves").at("state")));
                    }
                }
            }
            QToolTip::showText(help->globalPos(), Qt::convertFromPlainText(lines.join("\n")), viewport(),
                               visualItemRect(hovered));
            return true;
        }
    }
    return QListWidget::viewportEvent(event);
}

void GameList::SetGames(atri::Games games, const std::string& selectId, bool preserveSelection,
                        const std::vector<std::string>& favorites, const atri::SyncSummaries& summaries)
{
    const std::unordered_set<std::string_view> saved(favorites.begin(), favorites.end());
    QSet<QString> ids;
    if (preserveSelection)
    {
        for (auto* selected : selectedItems())
        {
            ids.insert(selected->data(GameId).toString());
        }
    }
    const auto focus = preserveSelection && currentItem() ? currentItem()->data(GameId).toString()
                                                          : QString::fromStdString(selectId);
    // 视图和数据按行对应，重建时不让中间选择触发详情更新。
    const QSignalBlocker block(this);
    clear();
    games_ = std::move(games);
    opacities_.assign(games_.size(), 0.0);
    bool attention = false;
    int selected = -1;
    for (const auto& game : games_)
    {
        const auto id = QString::fromStdString(game.id);
        if (id == focus)
        {
            selected = count();
        }
        // 先填好各字段再加入模型，避免每次 setData 都通知视图重排。
        auto* item = new QListWidgetItem(
            QString::fromStdString(game.display_title.empty() ? game.title : game.display_title));
        if (density_ == 2)
        {
            const auto rating =
                game.rating.empty() ? QString() : QString::fromStdString(game.rating) + "  ·  ";
            const auto maker = game.developer.empty()
                                   ? QString(Ui("开发商未知", "Unknown developer", "ブランド不明"))
                                   : QString::fromStdString(game.developer).simplified();
            item->setData(MoreInfo, rating + maker);
            item->setData(Recent, game.last_played.empty()
                                      ? QString(Ui("暂无记录", "No sessions", "プレイ履歴なし"))
                                      : history::Time(game.last_played));
        }
        item->setData(PlayTime, static_cast<qlonglong>(game.play_seconds));
        if (saved.contains(game.id))
        {
            item->setData(Favorite, true);
        }
        if (summaries.contains(game.id))
        {
            const auto& summary = summaries.at(game.id);
            for (const auto* state : {&summary.sessions, &summary.saves})
            {
                attention |= *state == "identity_conflict" || *state == "fork" || *state == "failed";
            }
            item->setData(SyncState, QString(Ui("时 %1 · 档 %2", "Time %1 · Saves %2", "時間 %1 · 保存 %2"))
                                         .arg(SyncLabel(summary.sessions), SyncLabel(summary.saves)));
        }
        item->setData(GameId, id);
        item->setData(PlayStatus, QString::fromStdString(game.status));
        item->setData(
            EditionName,
            game.editions.size() == 1
                ? QString::fromStdString(game.editions.front().name)
                : QString(Ui("%1 个版本", "%1 editions", "%1 バージョン")).arg(game.editions.size()));
        addItem(item);
    }
    setProperty("syncAttention", attention);
    if (preserveSelection)
    {
        // 排序后按作品身份重建连续区间，全选时只提交一个区间。
        QItemSelection ranges;
        int start = -1;
        for (int i = 0; i <= count(); ++i)
        {
            if (i < count() && ids.contains(item(i)->data(GameId).toString()))
            {
                start = start < 0 ? i : start;
            }
            else if (start >= 0)
            {
                ranges.select(model()->index(start, 0), model()->index(i - 1, 0));
                start = -1;
            }
        }
        selectionModel()->select(ranges, QItemSelectionModel::ClearAndSelect);
        setCurrentRow(selected, QItemSelectionModel::NoUpdate);
    }
    else
    {
        setCurrentRow(std::max(0, selected));
    }
    anchor_ = currentIndex();
    scrollToItem(currentItem());
}

const atri::Game* GameList::Current() const
{
    const auto selected = selectedItems();
    return selected.size() == 1 ? &games_[row(selected.front())] : nullptr;
}

std::vector<atri::EditTarget> GameList::Selection() const
{
    std::vector<atri::EditTarget> targets;
    for (int i = 0; i < count(); ++i)
    {
        if (item(i)->isSelected())
        {
            targets.emplace_back(games_[i].id, games_[i].revision);
        }
    }
    return targets;
}

bool GameList::CanActivate() const
{
    return Current() && currentItem() && currentItem()->isSelected();
}

void GameList::mousePressEvent(QMouseEvent* event)
{
    pressedMultiple_ = selectedItems().size() > 1 || event->modifiers() != Qt::NoModifier ||
                       event->button() != Qt::LeftButton;
    const auto index = indexAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton && index.isValid() &&
        event->modifiers().testFlag(Qt::ShiftModifier))
    {
        ExtendSelection(index, event->modifiers().testFlag(Qt::ControlModifier));
        event->accept();
        return;
    }
    anchor_ = index;
    OrderedList::mousePressEvent(event);
}

void GameList::ExtendSelection(const QModelIndex& index, bool append)
{
    if (!index.isValid())
    {
        return;
    }
    // 图标视图的矩形选择会跳过换行处的作品。鼠标和键盘都按显示顺序连选。
    if (!anchor_.isValid())
    {
        anchor_ = currentIndex().isValid() ? currentIndex() : index;
    }
    const auto first = std::min(anchor_.row(), index.row());
    const auto last = std::max(anchor_.row(), index.row());
    selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
    selectionModel()->select(QItemSelection(model()->index(first, 0), model()->index(last, 0)),
                             append ? QItemSelectionModel::Select : QItemSelectionModel::ClearAndSelect);
    scrollTo(index);
}

void GameList::keyPressEvent(QKeyEvent* event)
{
    const auto key = event->key();
    const auto mods = event->modifiers();
    if (key == Qt::Key_Return || key == Qt::Key_Enter)
    {
        if (!event->isAutoRepeat() && (mods & ~Qt::KeypadModifier) == Qt::NoModifier && CanActivate())
        {
            itemActivated(currentItem());
        }
        return;
    }
    if (key == Qt::Key_Space && mods == Qt::ControlModifier)
    {
        if (!event->isAutoRepeat() && currentItem())
        {
            anchor_ = currentIndex();
            currentItem()->setSelected(!currentItem()->isSelected());
        }
        return;
    }
    if (mods.testFlag(Qt::ShiftModifier))
    {
        CursorAction action;
        switch (key)
        {
        case Qt::Key_Left:
            action = MoveLeft;
            break;
        case Qt::Key_Right:
            action = MoveRight;
            break;
        case Qt::Key_Up:
            action = MoveUp;
            break;
        case Qt::Key_Down:
            action = MoveDown;
            break;
        case Qt::Key_Home:
            action = MoveHome;
            break;
        case Qt::Key_End:
            action = MoveEnd;
            break;
        case Qt::Key_PageUp:
            action = MovePageUp;
            break;
        case Qt::Key_PageDown:
            action = MovePageDown;
            break;
        default:
            OrderedList::keyPressEvent(event);
            return;
        }
        ExtendSelection(moveCursor(action, Qt::NoModifier), mods.testFlag(Qt::ControlModifier));
        return;
    }
    OrderedList::keyPressEvent(event);
    if (!mods.testFlag(Qt::ControlModifier))
    {
        anchor_ = currentIndex();
    }
}

void GameList::mouseDoubleClickEvent(QMouseEvent* event)
{
    event->accept();
    const auto point = event->position().toPoint();
    // 首次按下可能已把多选收缩到一项，不能把这次选择误判为打开或启动。
    if (event->button() != Qt::LeftButton || pressedMultiple_ || event->modifiers() != Qt::NoModifier ||
        !CanActivate() || itemAt(point) != currentItem())
    {
        return;
    }
    // Qt 默认双击还会发出 activated。封面卡片和列表缩略图只打开主页，避免顺带启动游戏。
    const auto inner = ItemContents(visualItemRect(currentItem()));
    if (viewMode() == IconMode || (!Compact() && ListCover(inner).contains(point)))
    {
        itemDoubleClicked(currentItem());
        return;
    }
    itemActivated(currentItem());
}
