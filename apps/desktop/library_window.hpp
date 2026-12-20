#pragma once

#include "application/library.hpp"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class GameList;
class QPushButton;

class LibraryWindow : public QWidget
{
  public:
    explicit LibraryWindow(const std::filesystem::path& directory);

  protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

  private:
    enum class Action
    {
        Add,
        Edit,
        Install
    };

    QWidget* Header();
    QWidget* Browser();
    QWidget* Details();
    void Refresh(const std::string& selectId = "");
    void ShowDetails();
    void ShowProgram();
    void ChooseCover();
    void EditMetadata();
    void ShowSessions();
    void ShowSaves();
    void Scan(const QString& root);
    void PreviewCover();
    void StartGame();
    void RelocateProgram();
    void EditGame(Action action);
    void RemoveGame();
    void ClearFilters();
    void Report(const atri::Error& error);
    const atri::Game* Current() const;

    atri::Library library_;
    QString directory_;
    QLineEdit* search_;
    QComboBox* filter_;
    QLabel* count_;
    GameList* items_;
    QWidget* empty_;
    QLabel* emptyMessage_;
    QPushButton* emptyAction_;
    QWidget* details_;
    QLabel* art_;
    QLabel* title_;
    QLabel* status_;
    QComboBox* programs_;
    QLabel* path_;
    QPushButton* launch_;
    QLabel* added_;
    QLabel* identity_;
};
