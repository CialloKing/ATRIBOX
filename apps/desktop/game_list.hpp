#pragma once

#include "application/batch_edit.hpp"

#include <QListWidget>
#include <functional>

class QComboBox;

struct Status
{
    const char* code;
    const char* name;
    const char* color;
};

Status StatusFor(const QString& code);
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
    explicit GameList(const QString& directory);
    void SetGrid(bool enabled);
    void SetGames(atri::Games games, const std::string& selectId);
    const atri::Game* Current() const;
    std::vector<atri::EditTarget> Selection() const;
    bool CanActivate() const;

  private:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void ResizeCells();

    QPersistentModelIndex anchor_;
    bool pressedMultiple_ = false;
    atri::Games games_;
    int cellWidth_ = 166;
};
