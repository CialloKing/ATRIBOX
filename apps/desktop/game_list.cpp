#include "game_list.hpp"

#include "application/sync.hpp"
#include "artwork.hpp"
#include "sync.hpp"
#include "theme.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTextDocument>
#include <QWheelEvent>

#include <algorithm>
#include <array>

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
    SyncState
};

QRect ItemContents(const QRect& cell)
{
    return cell.adjusted(12, 12, -12, -12);
}

QRect ListCover(const QRect& inner)
{
    return QRect(inner.topLeft(), QSize(inner.height() * 3 / 4, inner.height()));
}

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
        const auto sync = index.data(SyncState).toString();
        const int extra = sync.isEmpty() || compact ? 0 : 18;
        const auto art = grid ? inner.adjusted(0, 0, 0, -48 - extra) : ListCover(inner);
        if (!compact)
        {
            const auto pixels = art.size() * painter->device()->devicePixelRatioF();
            const bool small = pixels.boundedTo(ThumbnailSize) == pixels;
            PaintCover(*painter, art, Cover(directory_, index.data(GameId).toString(), small),
                       list_->ArtworkOpacity(index.row()));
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
        if (compact)
        {
            painter->restore();
            return;
        }
        font.setBold(false);
        font.setPixelSize(12);
        painter->setFont(font);
        if (!sync.isEmpty())
        {
            painter->setPen(option.palette.text().color());
            painter->drawText(QRect(x, y + 43, width, 18), Qt::AlignVCenter,
                              painter->fontMetrics().elidedText(sync, Qt::ElideRight, width));
        }
        painter->setPen(ReadableColor(QColor(status.color), background));
        painter->drawText(QRect(x, y + 24, 86, 18), Qt::AlignVCenter, QString("●  ") + status.name);
        painter->setPen(option.palette.color(QPalette::PlaceholderText));
        painter->drawText(QRect(x + 87, y + 24, width - 87, 18), Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data(EditionName).toString(),
                                                            Qt::ElideRight, width - 87));
        painter->restore();
    }

  private:
    GameList* list_;
    QString directory_;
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

void GameList::ResizeCells()
{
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
        const int visible = std::max(128, 24 + (area.height() - 72) * 3 / 4);
        const int columns = std::max(1, width / extent_);
        const int cell = std::min(visible, width / columns);
        setGridSize(QSize(cell, (cell - 24) * 4 / 3 + 72));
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

void GameList::SetGames(atri::Games games, const std::string& selectId, bool preserveSelection)
{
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
    // 列表只读取本机索引，多个目标取最需要处理的状态，悬停可核对各版本。
    struct Summary
    {
        std::string sessions, saves;
        QStringList details;
    };
    std::map<std::string, Summary> summaries;
    const auto states = atri::Sync(file_).Status();
    if (const auto* rows = std::get_if<atri::Sync::Json>(&states))
    {
        const std::vector<std::string> priority = {"",         "disabled",         "synced",
                                                   "unlinked", "pending_download", "pending_upload",
                                                   "fork",     "failed",           "identity_conflict"};
        for (const auto& row : *rows)
        {
            auto& summary = summaries[row.at("game_id").get<std::string>()];
            const auto update = [&](const char* module, std::string& current)
            {
                const auto value = row.at(module).at("state").get<std::string>();
                if (std::ranges::find(priority, value) > std::ranges::find(priority, current))
                {
                    current = value;
                }
                return SyncLabel(value);
            };
            summary.details << QString(Ui("%1 · %2   时间 %3   存档 %4", "%1 · %2   Time %3   Saves %4",
                                          "%1 · %2   時間 %3   セーブ %4"))
                                   .arg(QString::fromStdString(row.at("remote")),
                                        QString::fromStdString(row.at("edition")),
                                        update("sessions", summary.sessions), update("saves", summary.saves));
        }
    }
    int selected = -1;
    for (const auto& game : games_)
    {
        const auto id = QString::fromStdString(game.id);
        if (id == focus)
        {
            selected = count();
        }
        auto* item = new QListWidgetItem(
            QString::fromStdString(game.display_title.empty() ? game.title : game.display_title), this);
        item->setToolTip(Qt::convertFromPlainText(
            QString::fromStdString(game.display_title.empty() ? game.title : game.display_title)));
        if (const auto it = summaries.find(game.id); it != summaries.end())
        {
            const auto& summary = it->second;
            item->setData(SyncState, QString(Ui("时 %1 · 档 %2", "Time %1 · Saves %2", "時間 %1 · 保存 %2"))
                                         .arg(SyncLabel(summary.sessions), SyncLabel(summary.saves)));
            item->setToolTip(Qt::convertFromPlainText(item->text() + "\n" + summary.details.join("\n")));
        }
        item->setData(GameId, id);
        item->setData(PlayStatus, QString::fromStdString(game.status));
        item->setData(
            EditionName,
            game.editions.size() == 1
                ? QString::fromStdString(game.editions.front().name)
                : QString(Ui("%1 个版本", "%1 editions", "%1 バージョン")).arg(game.editions.size()));
    }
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
    pressedMultiple_ = selectedItems().size() > 1;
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
