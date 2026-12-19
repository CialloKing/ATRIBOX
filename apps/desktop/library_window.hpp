#pragma once

#include "application/library.hpp"

#include <QWidget>

class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

class LibraryWindow : public QWidget
{
  public:
    explicit LibraryWindow(const std::filesystem::path& directory);

  private:
    QWidget* Header();
    QWidget* Browser();
    QWidget* Details();
    void Refresh(const std::string& selectId = "");
    void ShowDetails();
    void ShowProgram();
    void StartGame();
    void Report(const atri::Error& error);
    const atri::Game* Current() const;

    atri::Library library_;
    QString directory_;
    atri::Games games_;
    QLineEdit* search_;
    QComboBox* filter_;
    QLabel* count_;
    QListWidget* items_;
    QLabel* empty_;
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
