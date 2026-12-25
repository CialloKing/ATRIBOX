#include "application/journal.hpp"
#include "application/sessions.hpp"
#include "artwork.hpp"
#include "history.hpp"
#include "library_window.hpp"
#include "ui.hpp"
#include "widgets.hpp"

#include <QComboBox>
#include <QFileDialog>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace atri;
using namespace desktop;

void LibraryWindow::ResetDetailTabs()
{
    // 快照与安装实例绑定。编辑作品或切换版本后，旧标签不能继续持有可操作的行。
    for (int i = 1; i < detailTabs_->count(); ++i)
    {
        if (auto* content = detailTabs_->widget(i)->layout())
        {
            while (auto* item = content->takeAt(0))
            {
                if (auto* widget = item->widget())
                {
                    widget->hide();
                    widget->deleteLater();
                }
                delete item;
            }
            delete content;
        }
    }
    LoadDetailTab(detailTabs_->currentIndex());
}

void LibraryWindow::LoadDetailTab(int index)
{
    if (index <= 0 || pageGame_.empty() || !Current() || Current()->id != pageGame_)
    {
        return;
    }
    auto* page = detailTabs_->widget(index);
    if (page->layout())
    {
        return;
    }
    if (index == 3)
    {
        SaveTimeline(*page, programs_->currentData().toString().toStdString());
        return;
    }
    auto* column = new QVBoxLayout(page);
    auto* controls = new QWidget;
    auto* tools = new QHBoxLayout(controls);
    tools->setContentsMargins(0, 0, 0, 0);
    column->addWidget(controls);
    const auto action = [&](const char* id)
    {
        auto* entry = gameMenu_->findChild<QAction*>(id);
        auto* button = Button(entry->text());
        connect(button, &QPushButton::clicked, entry, &QAction::trigger);
        tools->addWidget(button);
    };
    auto* list = new QListWidget;
    list->setWordWrap(true);
    list->setMinimumHeight(158);
    list->setAlternatingRowColors(true);
    column->addWidget(list, 1);
    if (index == 1)
    {
        action("ui.cast");
        CastSummary(*list);
    }
    else if (index == 2)
    {
        action("session.list");
        const auto result = Playtime(library_.File()).List(pageGame_);
        if (const auto* rows = std::get_if<Sessions>(&result))
        {
            for (const auto& row : *rows)
            {
                QString name;
                for (const auto& edition : Current()->editions)
                {
                    if (edition.id == row.edition_id)
                    {
                        name = Text(edition.name);
                    }
                }
                list->addItem(history::Time(row.started_at) + "     " + history::Duration(row.seconds) +
                              "     " + name);
            }
        }
        else
        {
            list->addItem(ErrorText(std::get<Error>(result)));
        }
    }
    else
    {
        const Journal journal(library_.File());
        const bool pictures = index == 5;
        if (!pictures)
        {
            action("review.show");
            action("route.list");
            const auto personal = journal.Personal(pageGame_);
            if (const auto* info = std::get_if<Journal::Json>(&personal))
            {
                for (auto* key : {"note", "comment"})
                {
                    if (info->at(key) != "")
                    {
                        list->addItem(Text(info->at(key)));
                    }
                }
            }
        }
        else
        {
            action("screenshot.list");
            list->setIconSize(QSize(150, 90));
        }
        const auto result = pictures ? journal.Gallery(pageGame_) : journal.Routes(pageGame_);
        if (const auto* records = std::get_if<Journal::Json>(&result))
        {
            for (const auto& item : records->at("items"))
            {
                // 被隐藏的剧透记录不含身份，只有独立管理视图能主动揭示。
                if (!item.contains("id"))
                {
                    list->addItem(Ui("已隐藏剧透", "Spoiler hidden", "ネタバレ非表示"));
                    continue;
                }
                if (!pictures)
                {
                    list->addItem(Text(item.at("name")) + "    " + Text(item.value("note", "")));
                    continue;
                }
                auto* row = new QListWidgetItem(history::Time(item.at("created_at")), list);
                const auto id = item.at("id").get<std::string>();
                row->setData(Qt::UserRole, Text(id));
                row->setCheckState(settings_.value("shots/" + Text(id), false).toBool() ? Qt::Checked
                                                                                        : Qt::Unchecked);
                try
                {
                    const auto image = ReadCover(PathText(journal.Picture(id)));
                    row->setIcon(QPixmap::fromImage(
                        image.scaled(list->iconSize(), Qt::KeepAspectRatio, Qt::SmoothTransformation)));
                }
                catch (const Error& error)
                {
                    row->setText(ErrorText(error));
                }
                catch (const std::filesystem::filesystem_error&)
                {
                    row->setText(Ui("无法打开截图", "Cannot open screenshot", "画像を開けません"));
                }
            }
        }
        else
        {
            list->addItem(ErrorText(std::get<Error>(result)));
        }
        if (pictures)
        {
            auto* favorites = Button(Ui("只看收藏", "Favorites only", "お気に入りのみ"));
            favorites->setCheckable(true);
            tools->addWidget(favorites);
            auto* save = Button(Ui("导出截图…", "Export PNG…", "画像を保存…"));
            tools->addWidget(save);
            tools->addWidget(Label(Ui("勾选收藏", "Check to save a favorite", "チェックでお気に入り")));
            connect(list, &QListWidget::itemChanged, list,
                    [this, favorites](QListWidgetItem* row)
                    {
                        const bool checked = row->checkState() == Qt::Checked;
                        settings_.setValue("shots/" + row->data(Qt::UserRole).toString(), checked);
                        row->setHidden(!checked && favorites->isChecked());
                    });
            connect(favorites, &QPushButton::toggled, list,
                    [list](bool on)
                    {
                        for (int i = 0; i < list->count(); ++i)
                        {
                            auto* row = list->item(i);
                            row->setHidden(on && row->checkState() != Qt::Checked);
                        }
                    });
            save->setEnabled(false);
            connect(list, &QListWidget::currentRowChanged, save,
                    [list, save]
                    {
                        save->setEnabled(list->currentItem() &&
                                         list->currentItem()->data(Qt::UserRole).isValid());
                    });
            connect(save, &QPushButton::clicked, list,
                    [this, list, journal]
                    {
                        auto* row = list->currentItem();
                        if (!row || row->isHidden() || !Current())
                        {
                            return;
                        }
                        const auto game = *Current();
                        const auto id = row->data(Qt::UserRole).toString();
                        const auto path =
                            QFileDialog::getSaveFileName(this, brandName, id + ".png", "PNG (*.png)");
                        if (path.isEmpty() ||
                            !std::holds_alternative<Game>(library_.Show(game.id, game.revision)))
                        {
                            return;
                        }
                        try
                        {
                            QFile input(PathText(journal.Picture(id.toStdString())));
                            QSaveFile output(path);
                            if (input.open(QFile::ReadOnly) && output.open(QFile::WriteOnly) &&
                                output.write(input.readAll()) == input.size() && output.commit())
                            {
                                Notify(*this, Ui("已导出截图", "Screenshot exported", "画像を保存しました"));
                                return;
                            }
                        }
                        catch (const Error& error)
                        {
                            Report(error);
                            return;
                        }
                        catch (const std::filesystem::filesystem_error&)
                        {
                        }
                        QMessageBox::warning(this, brandName,
                                             Ui("截图导出失败", "Export failed", "保存できませんでした"));
                    });
        }
    }
    tools->addStretch();
    if (!list->count())
    {
        list->addItem(Ui("暂无记录", "No entries yet", "データがありません"));
    }
}
