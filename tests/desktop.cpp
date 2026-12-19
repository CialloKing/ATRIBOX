#include "library_window.hpp"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QTemporaryDir>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QTemporaryDir profile;
    if (!profile.isValid() || argc != 2)
    {
        return 1;
    }
    const auto cli = app.arguments().at(1);
    QProcess add;
    add.start(cli, QStringList() << "--data-dir" << profile.path() << "game" << "add" << "--title"
                                 << "星空" << "--executable" << cli);
    if (!add.waitForFinished(5000) || add.exitCode() != 0)
    {
        return 2;
    }

    LibraryWindow window(profile.path().toStdWString());
    window.show();
    app.processEvents();
    auto* items = window.findChild<QListWidget*>();
    auto* title = window.findChild<QLabel*>("title");
    auto* search = window.findChild<QLineEdit*>();
    if (items->count() != 1 || items->viewMode() != QListView::IconMode || title->text() != "星空")
    {
        return 3;
    }
    for (auto* button : window.findChildren<QPushButton*>())
    {
        if (button->text() == "列表")
        {
            button->click();
        }
    }
    search->setText("无匹配");
    if (items->count() != 0 || title->isVisible())
    {
        return 4;
    }
    search->clear();
    const auto* program = window.findChild<QComboBox*>("installations");
    if (items->viewMode() != QListView::ListMode || !title->isVisible() ||
        !program->currentText().contains("atribox-cli.exe"))
    {
        return 5;
    }
    return 0;
}
