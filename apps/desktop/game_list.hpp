#pragma once

#include "application/library.hpp"

#include <QListWidget>

class QComboBox;

struct Status
{
    const char* code;
    const char* name;
    const char* color;
};

const Status& StatusFor(const QString& code);
void AddStatuses(QComboBox& box);

class GameList : public QListWidget
{
  public:
    explicit GameList(const QString& directory);
    void SetGrid(bool enabled);
    void SetGames(atri::Games games, const std::string& selectId);
    const atri::Game* Current() const;

  private:
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void ResizeCells();

    atri::Games games_;
    int cellWidth_ = 166;
};
