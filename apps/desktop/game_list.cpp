#include "game_list.hpp"

#include "artwork.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QPainter>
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
    EditionName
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
        const auto& status = StatusFor(index.data(PlayStatus).toString());
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(selected ? QPen(QColor("#368ceb"), 2) : QPen(Qt::NoPen));
        if (!grid || selected || option.state.testFlag(QStyle::State_MouseOver))
        {
            painter->setBrush(selected ? option.palette.base().color().lightness() < 128 ? QColor("#274870")
                                                                                         : QColor("#e6f2ff")
                                       : option.palette.base().color());
            painter->drawRoundedRect(rect, 12, 12);
        }

        const auto inner = rect.adjusted(9, 9, -9, -9);
        const auto art = grid ? inner.adjusted(0, 0, 0, -48) : QRect(inner.topLeft(), QSize(42, 56));
        PaintCover(*painter, art, Cover(directory_, index.data(GameId).toString()));
        const int x = grid ? inner.left() : art.right() + 16;
        const int y = grid ? art.bottom() + 6 : inner.top() + 4;
        const int width = inner.right() - x + 1;
        QFont font = option.font;
        font.setBold(true);
        painter->setFont(font);
        painter->setPen(option.palette.text().color());
        painter->drawText(QRect(x, y, width, 22), Qt::AlignVCenter,
                          painter->fontMetrics().elidedText(index.data().toString(), Qt::ElideRight, width));
        font.setBold(false);
        font.setPixelSize(12);
        painter->setFont(font);
        painter->setPen(
            QColor(status.color).lighter(option.palette.base().color().lightness() < 128 ? 155 : 100));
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

GameList::GameList(const QString& directory)
{
    setAccessibleName(Ui("作品", "Games", "作品"));
    setItemDelegate(new GameDelegate(this, directory));
    setSelectionMode(SingleSelection);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(ScrollPerPixel);
    setUniformItemSizes(true);
    setMouseTracking(true);
    SetGrid(true);
}

void GameList::SetGrid(bool enabled)
{
    setViewMode(enabled ? IconMode : ListMode);
    setMovement(Static);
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
    const int width = viewport()->width();
    if (viewMode() == IconMode)
    {
        const int cell = width / std::max(1, width / cellWidth_);
        setGridSize(QSize(cell, (cell - 24) * 4 / 3 + 72));
    }
    else
    {
        setGridSize(QSize(width, 80));
    }
}

void GameList::wheelEvent(QWheelEvent* event)
{
    if (viewMode() != IconMode || !event->modifiers().testFlag(Qt::ControlModifier))
    {
        QListWidget::wheelEvent(event);
        return;
    }
    cellWidth_ = std::clamp(cellWidth_ + event->angleDelta().y() / 6, 128, 292);
    ResizeCells();
    scrollToItem(currentItem());
    event->accept();
}

void GameList::SetGames(atri::Games games, const std::string& selectId)
{
    // 视图和数据按行对应，重建时不让中间选择触发详情更新。
    const QSignalBlocker block(this);
    clear();
    games_ = std::move(games);
    int selected = 0;
    for (const auto& game : games_)
    {
        if (game.id == selectId)
        {
            selected = count();
        }
        auto* item = new QListWidgetItem(
            QString::fromStdString(game.display_title.empty() ? game.title : game.display_title), this);
        item->setToolTip(Qt::convertFromPlainText(
            QString::fromStdString(game.display_title.empty() ? game.title : game.display_title)));
        item->setData(GameId, QString::fromStdString(game.id));
        item->setData(PlayStatus, QString::fromStdString(game.status));
        item->setData(
            EditionName,
            game.editions.size() == 1
                ? QString::fromStdString(game.editions.front().name)
                : QString(Ui("%1 个版本", "%1 editions", "%1 バージョン")).arg(game.editions.size()));
    }
    setCurrentRow(selected);
}

const atri::Game* GameList::Current() const
{
    const int row = currentRow();
    return row >= 0 && row < static_cast<int>(games_.size()) ? &games_[row] : nullptr;
}
