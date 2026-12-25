#include "application/operations.hpp"
#include "application/privacy.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QVBoxLayout>

#include <functional>

namespace
{
struct Command
{
    QString id;
    QString text;
    QKeySequence shortcut;
    std::function<void()> run;
};

int ChooseCommand(QWidget* parent, const QList<Command>& commands)
{
    QDialog panel(parent);
    panel.setObjectName("commandPalette");
    panel.setProperty("libraryReport", true);
    panel.setWindowTitle(Ui("命令面板", "Command palette", "コマンドパレット"));
    panel.resize(520, 440);
    QVBoxLayout layout(&panel);
    QLineEdit query;
    query.setPlaceholderText(
        Ui("搜索操作名称或命令 ID", "Search actions or command IDs", "操作名または ID で検索"));
    query.setAccessibleName(query.placeholderText());
    query.setClearButtonEnabled(true);
    layout.addWidget(&query);
    QListWidget choices;
    choices.setObjectName("commands");
    choices.setAccessibleName(panel.windowTitle());
    choices.setStyleSheet("QListWidget::item { padding: 8px; border-radius: 6px; }");
    layout.addWidget(&choices);
    QLabel hint;
    layout.addWidget(&hint);
    for (const auto& command : commands)
    {
        auto label = command.text;
        if (!command.shortcut.isEmpty())
        {
            label += "      " + command.shortcut.toString(QKeySequence::NativeText);
        }
        auto* row = new QListWidgetItem(label, &choices);
        row->setData(Qt::UserRole, command.id);
        row->setToolTip(command.id);
    }
    const auto filter = [&]
    {
        const auto term = query.text().trimmed();
        int first = -1;
        for (int i = 0; i < choices.count(); ++i)
        {
            auto* row = choices.item(i);
            const bool match = row->text().contains(term, Qt::CaseInsensitive) ||
                               commands[i].id.contains(term, Qt::CaseInsensitive);
            row->setHidden(!match);
            if (match && first < 0)
            {
                first = i;
            }
        }
        choices.setCurrentRow(first);
        hint.setText(first < 0
                         ? Ui("没有匹配的操作", "No matching actions", "該当する操作がありません")
                         : Ui("↑ ↓ 选择    Enter 执行    Esc 取消", "↑ ↓ Select    Enter Run    Esc Cancel",
                              "↑ ↓ 選択    Enter 実行    Esc キャンセル"));
    };
    QObject::connect(&query, &QLineEdit::textChanged, &panel, filter);
    QObject::connect(&query, &QLineEdit::returnPressed, &panel,
                     [&]
                     {
                         if (choices.currentRow() >= 0)
                         {
                             panel.accept();
                         }
                     });
    QObject::connect(&choices, &QListWidget::itemActivated, &panel, &QDialog::accept);
    QObject::connect(&choices, &QListWidget::itemClicked, &panel, &QDialog::accept);
    const auto move = [&](Qt::Key key, int delta)
    {
        auto* shortcut = new QShortcut(QKeySequence(key), &query);
        shortcut->setContext(Qt::WidgetShortcut);
        QObject::connect(shortcut, &QShortcut::activated, &panel,
                         [&, delta]
                         {
                             for (int i = choices.currentRow() + delta; i >= 0 && i < choices.count();
                                  i += delta)
                             {
                                 if (!choices.item(i)->isHidden())
                                 {
                                     choices.setCurrentRow(i);
                                     break;
                                 }
                             }
                         });
    };
    move(Qt::Key_Up, -1);
    move(Qt::Key_Down, 1);
    filter();
    query.setFocus();
    return panel.exec() == QDialog::Accepted && choices.currentItem() && !choices.currentItem()->isHidden()
               ? choices.currentRow()
               : -1;
}
} // namespace

void LibraryWindow::ShowCommands()
{
    const auto gameId = Current() ? Current()->id : std::string();
    const auto revision = Current() ? Current()->revision : 0;
    const auto multiple = batch_->isVisible();
    const auto installation = programs_->currentData();
    const auto edition = programs_->currentData(editionRole);
    const auto valid = [&]
    {
        // 隐私通知按秒轮询。打开面板和执行之间再核对一次，避免旧选择指向另一部作品。
        const auto* game = Current();
        if ((game ? game->id != gameId || game->revision != revision : !gameId.empty()) ||
            batch_->isVisible() != multiple || installation != programs_->currentData() ||
            edition != programs_->currentData(editionRole))
        {
            return false;
        }
        if (!game && !multiple)
        {
            return true;
        }
        const auto generation = atri::PrivacyGeneration(library_.File());
        const auto* epoch = std::get_if<std::int64_t>(&generation);
        return epoch && *epoch == privacyGeneration_ &&
               (!game || std::holds_alternative<atri::Game>(library_.Show(game->id, game->revision)));
    };
    if (!valid())
    {
        Refresh("", true);
        return;
    }
    QList<Command> commands;
    const auto add =
        [&](const QString& id, const QString& text, const QKeySequence& shortcut, std::function<void()> run)
    {
        // 面板只转发界面已注册的按钮与菜单。输入框不得直接执行命令或传入参数。
        if (!id.startsWith("ui.") && !atri::FindOperation(id.toStdString()))
        {
            return;
        }
        commands.emplaceBack(id, text, shortcut, std::move(run));
    };
    add("game.search", search_->accessibleName(), QKeySequence::Find,
        [this]
        {
            Navigate(Page::Library);
            search_->setFocus(Qt::ShortcutFocusReason);
            search_->selectAll();
        });
    const bool single = page_ == Page::Library && items_->CanActivate();
    for (auto* button : content_->findChildren<QPushButton*>())
    {
        const auto id = button->property("command").toString();
        if (id.isEmpty() || !button->isVisible() || !button->isEnabled() ||
            (!single && details_->isAncestorOf(button)) ||
            (button->isChecked() && button->group() && button != libraryButton_))
        {
            continue;
        }
        const auto label = button->text();
        add(id, label, button->shortcut(),
            [target = QPointer<QPushButton>(button), label]
            {
                if (target && target->isVisible() && target->isEnabled() && target->text() == label)
                {
                    target->click();
                }
            });
    }
    auto actions = content_->actions();
    if (single)
    {
        actions.append(gameMenu_->findChildren<QAction*>());
    }
    for (auto* action : actions)
    {
        if (!action->isEnabled() || !action->isVisible() || action->objectName().isEmpty())
        {
            continue;
        }
        const auto key =
            action->objectName() == "ui.preview" ? QKeySequence(Qt::Key_Space) : action->shortcut();
        add(action->objectName(), action->text(), key,
            [target = QPointer<QAction>(action)]
            {
                if (target && target->isEnabled() && target->isVisible())
                {
                    target->trigger();
                }
            });
    }
    const auto state = state_;
    const int choice = ChooseCommand(this, commands);
    if (!valid())
    {
        Refresh("", true);
        return;
    }
    if (choice >= 0)
    {
        // 切回与启动共用一个操作，不能在用户选择期间变成另一种意图。
        if (commands[choice].id == "game.launch" && state != state_)
        {
            return;
        }
        commands[choice].run();
    }
}
