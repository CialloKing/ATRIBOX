#include "game_list.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QTextDocument>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
using namespace atri;

QString Name(const Collection& item)
{
    return item.id == "favorites" ? Ui("★ 收藏夹", "★ Favorites", "★ お気に入り")
                                  : QString::fromStdString(item.name);
}
} // namespace

QWidget* LibraryWindow::CollectionPanel()
{
    auto* panel = new QWidget;
    auto* column = new QVBoxLayout(panel);
    column->setContentsMargins(0, 0, 0, 0);
    auto* add = new QPushButton(Symbol(*this, Glyph::Plus), Ui("新建分类", "New list", "分類を追加"));
    column->addWidget(add);
    connect(add, &QPushButton::clicked, this,
            [this]
            {
                EditCollection();
            });
    rules_ = new QComboBox;
    rules_->setObjectName("smartRules");
    rules_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    column->addWidget(rules_);
    connect(rules_, &QComboBox::activated, this,
            [this]
            {
                const auto id = rules_->currentData().toString();
                if (id.isEmpty())
                {
                    EditFilters();
                    return;
                }
                LoadRule(settings_.value("smart/" + id).toMap());
            });
    folders_ = new OrderedList;
    folders_->setObjectName("collections");
    folders_->setAccessibleName(Ui("分类", "Collections", "分類"));
    folders_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    folders_->setStyleSheet("QListWidget::item { padding: 9px 5px; border-radius: 6px; }");
    folders_->EnableOrder(
        [this](const std::string& id, const std::string& before)
        {
            MoveItem(id, "", before.starts_with("status:") ? "" : before);
        });
    column->addWidget(folders_, 1);
    auto select = [this](QListWidgetItem* item)
    {
        const auto id = item->data(Qt::UserRole).toString().toStdString();
        if (id.starts_with("status:"))
        {
            Navigate(Page::Library);
            collection_.clear();
            ClearFilters();
            filter_->setCurrentIndex(filter_->findData(QString::fromStdString(id.substr(7))));
            return;
        }
        if (page_ != Page::Library || id != collection_)
        {
            Navigate(Page::Library);
            developer_.clear();
            collection_ = id;
            ClearFilters();
            Refresh();
        }
    };
    connect(folders_, &QListWidget::itemClicked, this, select);
    connect(folders_, &QListWidget::itemActivated, this, select);
    folders_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(folders_, &QWidget::customContextMenuRequested, this,
            [this](QPoint point)
            {
                const auto* item = folders_->itemAt(point);
                if (!item)
                {
                    return;
                }
                const auto id = item->data(Qt::UserRole).toString().toStdString();
                if (id == "favorites" || id.starts_with("status:"))
                {
                    return;
                }
                QMenu menu(this);
                auto* rename = menu.addAction(Ui("重命名…", "Rename…", "名前を変更…"));
                auto* remove = menu.addAction(Ui("删除分类…", "Delete collection…", "分類を削除…"));
                const auto* choice = menu.exec(folders_->viewport()->mapToGlobal(point));
                if (choice == rename)
                {
                    EditCollection(id);
                }
                else if (choice == remove &&
                         QMessageBox::question(this, brandName,
                                               Ui("删除此分类？作品和游戏文件都会保留。",
                                                  "Delete this collection? Games and files will be kept.",
                                                  "分類を削除しますか？作品とファイルは残ります。"),
                                               QMessageBox::Yes | QMessageBox::No,
                                               QMessageBox::No) == QMessageBox::Yes)
                {
                    const auto result = Collections(library_.File()).Remove(id);
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        Report(*error);
                    }
                    Refresh();
                }
            });
    developerHeading_ = new QLabel(Ui("开发商", "Developers", "ブランド"));
    developerHeading_->setObjectName("caption");
    column->addWidget(developerHeading_);
    developers_ = new QListWidget;
    developers_->setObjectName("developers");
    developers_->setAccessibleName(developerHeading_->text());
    developers_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    developers_->setStyleSheet(folders_->styleSheet());
    column->addWidget(developers_, 1);
    const auto selectDeveloper = [this](QListWidgetItem* item)
    {
        const auto name = item->data(Qt::UserRole).toString().toStdString();
        if (page_ != Page::Library || developer_ != name)
        {
            Navigate(Page::Library);
            collection_.clear();
            ClearFilters();
            developer_ = name;
            Refresh();
        }
    };
    connect(developers_, &QListWidget::itemClicked, this, selectDeveloper);
    connect(developers_, &QListWidget::itemActivated, this, selectDeveloper);
    return panel;
}

const Collection* LibraryWindow::SelectedCollection() const
{
    const auto found = std::ranges::find(collections_, collection_, &Collection::id);
    return found == collections_.end() ? nullptr : &*found;
}

void LibraryWindow::UpdateDevelopers()
{
    const QSignalBlocker block(developers_);
    developers_->clear();
    const auto result = library_.Developers();
    if (const auto* groups = std::get_if<DeveloperGroups>(&result))
    {
        for (const auto& [name, ids] : *groups)
        {
            const auto title = QString::fromStdString(name);
            const auto count = QString("  ·  %1").arg(ids.size());
            const auto font = developers_->fontMetrics();
            auto* item = new QListWidgetItem(
                font.elidedText(title, Qt::ElideRight, 104 - font.horizontalAdvance(count)) + count,
                developers_);
            item->setData(Qt::UserRole, title);
            item->setToolTip(Qt::convertFromPlainText(title + count));
            if (developer_ == name)
            {
                developers_->setCurrentItem(item);
            }
        }
    }
    if (!developers_->currentItem() && !conditions_.contains("developer"))
    {
        // 隐藏最后一部作品后也要丢弃原厂商名称和选中状态。
        developer_.clear();
    }
    developerHeading_->setVisible(developers_->count() > 0);
    developers_->setVisible(developers_->count() > 0);
}

void LibraryWindow::UpdateCollections()
{
    auto result = Collections(library_.File()).List();
    const QSignalBlocker block(folders_);
    folders_->clear();
    const auto selected = batchCollection_->currentData();
    batchCollection_->clear();
    collections_.clear();
    if (auto* values = std::get_if<CollectionList>(&result))
    {
        collections_ = std::move(*values);
    }
    UpdateDevelopers();
    const bool manual = SelectedCollection() != nullptr;
    if (!manual)
    {
        collection_.clear();
    }
    for (const auto& entry : collections_)
    {
        const auto name = Name(entry);
        batchCollection_->addItem(name, QString::fromStdString(entry.id));
        auto* row = new QListWidgetItem(name + QString("  ·  %1").arg(entry.games.size()), folders_);
        row->setData(Qt::UserRole, QString::fromStdString(entry.id));
        row->setToolTip(Qt::convertFromPlainText(row->text()));
        if (entry.id == "favorites")
        {
            row->setFlags(row->flags() & ~Qt::ItemIsDragEnabled);
        }
        if (entry.id == collection_)
        {
            folders_->setCurrentItem(row);
        }
    }
    for (const auto* code : {"playing", "wishlist", "completed", "paused"})
    {
        auto* row = new QListWidgetItem(StatusFor(code).name, folders_);
        row->setData(Qt::UserRole, "status:" + QString(code));
        row->setFlags(row->flags() & ~Qt::ItemIsDragEnabled);
        if (!manual && filter_->currentData() == code)
        {
            folders_->setCurrentItem(row);
        }
    }
    batchCollection_->setCurrentIndex(qMax(0, batchCollection_->findData(selected)));
    sort_->setVisible(!manual);
    direction_->setVisible(!manual);
    UpdateCollectionOrder();
}

void LibraryWindow::UpdateCollectionOrder()
{
    const bool reorder = SelectedCollection() && search_->text().isEmpty();
    manualOrder_->setVisible(reorder);
    if (reorder)
    {
        items_->EnableOrder(
            [this, id = collection_](const std::string& game, const std::string& before)
            {
                MoveItem(id, game, before);
            });
    }
    else
    {
        items_->EnableOrder(nullptr);
    }
}

void LibraryWindow::MoveItem(const std::string& id, const std::string& game, const std::string& before)
{
    const auto result = Collections(library_.File()).Move(id, game, before);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
    }
    // 鼠标事件返回后再替换列表中的当前项。
    QTimer::singleShot(0, this,
                       [this]
                       {
                           Refresh();
                       });
}

void LibraryWindow::EditCollection(const std::string& id)
{
    const auto it = std::ranges::find(collections_, id, &Collection::id);
    const auto title = it == collections_.end() ? QString() : Name(*it);
    const auto name = QInputDialog::getText(this, brandName, Ui("分类名称", "Collection name", "分類名"),
                                            QLineEdit::Normal, title)
                          .trimmed();
    if (name.isEmpty())
    {
        return;
    }
    const auto result = Collections(library_.File()).Save(id, name.toStdString());
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
    }
    Refresh();
}

void LibraryWindow::SetMember(const std::string& id, bool member)
{
    if (!Current())
    {
        return;
    }
    const auto result = Collections(library_.File()).SetMember(id, Current()->id, member);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
    }
    Refresh();
}

void LibraryWindow::Membership()
{
    if (!Current())
    {
        return;
    }
    const auto game = Current()->id;
    QMenu menu(this);
    for (const auto& item : collections_)
    {
        auto* entry = menu.addAction(Name(item).replace("&", "&&"));
        entry->setCheckable(true);
        entry->setChecked(item.Contains(game));
        entry->setData(QString::fromStdString(item.id));
    }
    menu.addSeparator();
    auto* create = menu.addAction(Ui("新建分类…", "New collection…", "分類を追加…"));
    const auto* choice = menu.exec(QCursor::pos());
    if (choice == create)
    {
        EditCollection();
    }
    else if (choice && Current() && Current()->id == game)
    {
        SetMember(choice->data().toString().toStdString(), choice->isChecked());
    }
}
