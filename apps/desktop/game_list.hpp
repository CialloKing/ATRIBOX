#pragma once

#include "application/batch_edit.hpp"
#include "application/sync.hpp"

#include <QListWidget>
#include <array>
#include <functional>

class QComboBox;
class QSettings;
class QPushButton;

struct Status
{
    const char* code;
    const char* name;
    const char* color;
};

Status StatusFor(const QString& code);
std::array<Status, 3> GameStatuses();
void AddStatuses(QComboBox& box);

class OrderedList : public QListWidget
{
  public:
    using Move = std::function<void(const std::string&, const std::string&)>;
    void EnableOrder(Move move);

  protected:
    void mousePressEvent(QMouseEvent* event) override;

  private:
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    QPoint pressed_;
    QPersistentModelIndex source_;
    bool dragging_ = false;
    Move move_;
};

class GameList : public OrderedList
{
  public:
    GameList(const QString& directory, QSettings& settings);
    void SetLayout(const QString& view);
    bool Compact() const;
    int CaptionHeight() const;
    qreal ArtworkOpacity(int row);
    int HoverInset(const QModelIndex& index) const;
    void SetGames(atri::Games games, const std::string& selectId, bool preserveSelection = false,
                  const std::vector<std::string>& favorites = {}, const atri::SyncSummaries& summaries = {});
    void QuickActions(QPushButton* play, QPushButton* favorite, QMenu* menu);
    const atri::Game* Current() const;
    std::vector<atri::EditTarget> Selection() const;
    bool CanActivate() const;

  private:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void ExtendSelection(const QModelIndex& index, bool append);
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    bool viewportEvent(QEvent* event) override;
    void ResizeCells();

    QWidget* quick_ = nullptr;
    QPushButton* star_ = nullptr;
    QPersistentModelIndex hovered_;
    double lift_ = 0;
    QPersistentModelIndex anchor_;
    bool pressedMultiple_ = false;
    atri::Games games_;
    std::vector<qreal> opacities_;
    std::filesystem::path file_;
    QSettings& settings_;
    QString view_;
    int extent_ = 166;
    int density_ = 1;
};
