#include "library_window.hpp"

#include "application/sessions.hpp"
#include "artwork.hpp"
#include "batch_metadata.hpp"
#include "game_list.hpp"
#include "subject.hpp"
#include "sync.hpp"
#include "ui.hpp"

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QTextDocument>
#include <QVBoxLayout>

namespace
{
using namespace atri;

QString Title(const Game& game)
{
    return QString::fromStdString(game.display_title.empty() ? game.title : game.display_title);
}

QLabel* Heading(const QString& text)
{
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    label->setObjectName("heading");
    return label;
}
} // namespace

QWidget* LibraryWindow::Navigation()
{
    auto* sidebar = new QWidget;
    sidebar->setFixedWidth(156);
    auto* column = new QVBoxLayout(sidebar);
    column->setContentsMargins(12, 18, 8, 12);
    auto* pages = new QButtonGroup(sidebar);
    homeButton_ = new QPushButton(Ui("首页", "Home", "ホーム"));
    homeButton_->setObjectName("openHome");
    libraryButton_ = new QPushButton(Ui("全部作品", "All games", "すべての作品"));
    libraryButton_->setObjectName("openLibrary");
    homeButton_->setProperty("command", "ui.home");
    libraryButton_->setProperty("command", "game.list");
    homeButton_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_1));
    libraryButton_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_2));
    QList<QPushButton*> buttons;
    buttons << homeButton_ << libraryButton_;
    for (auto* button : buttons)
    {
        pages->addButton(button);
        button->setCheckable(true);
        column->addWidget(button);
        connect(button, &QPushButton::clicked, this,
                [this]
                {
                    collection_.clear();
                    developer_.clear();
                    ClearFilters();
                    Refresh();
                    if (homeButton_->isChecked())
                    {
                        homeButton_->setFocus(Qt::ShortcutFocusReason);
                    }
                    else
                    {
                        (items_->isVisible() ? static_cast<QWidget*>(items_) : search_)
                            ->setFocus(Qt::ShortcutFocusReason);
                    }
                });
    }
    libraryButton_->setChecked(true);
    auto* center = new QPushButton(Ui("同步中心", "Sync center", "同期センター"));
    center->setObjectName("openSyncCenter");
    column->addWidget(center);
    metadataProgress_ = new QLabel;
    metadataProgress_->setObjectName("small");
    metadataProgress_->setWordWrap(true);
    metadataProgress_->hide();
    column->addWidget(metadataProgress_);
    connect(center, &QPushButton::clicked, this,
            [this]
            {
                SyncCenter(*this, library_.File());
                Refresh("", true);
            });
    column->addSpacing(14);
    auto* fill = new QPushButton(Ui("补全资料", "Fill metadata", "資料補完"));
    auto* scope = new QMenu(fill);
    fill->setMenu(scope);
    column->addWidget(fill);
    auto* selection = scope->addAction(Ui("所选作品…", "Selected games…", "選択作品…"));
    scope->addAction(Ui("全部可见作品…", "All visible games…", "表示可能な全作品…"));
    connect(scope, &QMenu::aboutToShow, this,
            [this, selection]
            {
                selection->setEnabled(!items_->selectedItems().empty());
            });
    connect(scope, &QMenu::triggered, this,
            [this, selection](QAction* action)
            {
                std::vector<BatchItem> targets;
                if (action == selection)
                {
                    for (const auto& item : items_->Selection())
                    {
                        auto& target = targets.emplace_back();
                        target.game = item.id;
                        target.context = QString::fromStdString(item.id);
                    }
                }
                else
                {
                    const auto games = library_.List();
                    if (const auto* error = std::get_if<Error>(&games))
                    {
                        Report(*error);
                        return;
                    }
                    for (const auto& game : std::get<Games>(games))
                    {
                        auto& target = targets.emplace_back();
                        target.game = game.id;
                        target.context = QString::fromStdString(game.id);
                    }
                }
                if (!targets.empty())
                {
                    ReviewBatch(this, library_, targets, true, ImportSources(PreferredLanguage(settings_)));
                    Refresh();
                }
            });
    column->addWidget(CollectionPanel(), 1);
    return sidebar;
}

void LibraryWindow::ShowHome()
{
    homeStamp_.clear();
    const auto stamp = library_.ActivityStamp();
    if (const auto* current = std::get_if<std::string>(&stamp))
    {
        homeStamp_ = *current;
    }
    auto* page = new QWidget;
    home_->setWidget(page);
    auto* column = new QVBoxLayout(page);
    column->setContentsMargins(24, 22, 24, 24);
    column->setSpacing(18);
    auto* bar = new QHBoxLayout;
    bar->addWidget(Heading(Ui("首页", "Home", "ホーム")));
    bar->addStretch();
    column->addLayout(bar);
    const auto list = [this](const std::string& sort)
    {
        return library_.List("", "", settings_.value("primary").toString().toStdString(), "",
                             LibraryView(sort));
    };
    const auto played = list("-last_played");
    const auto added = list("-created_at");
    QList<const Result<Games>*> results;
    results << &played << &added;
    for (const auto* result : results)
    {
        if (const auto* error = std::get_if<Error>(result))
        {
            Report(*error);
            return;
        }
    }
    const auto& games = std::get<Games>(played);
    if (games.empty())
    {
        auto* add = new QPushButton(Ui("＋ 添加第一部作品", "＋ Add your first game", "＋ 最初の作品を追加"));
        add->setObjectName("primary");
        connect(add, &QPushButton::clicked, this,
                [this]
                {
                    AddGame();
                });
        column->addStretch();
        column->addWidget(add, 0, Qt::AlignCenter);
        column->addStretch();
        return;
    }
    auto* random = new QPushButton(Ui("随机挑选", "Pick a game", "ランダムに選ぶ"));
    random->setObjectName("randomGame");
    connect(random, &QPushButton::clicked, this,
            [this]
            {
                const auto result = library_.List();
                if (const auto* error = std::get_if<Error>(&result))
                {
                    Report(*error);
                    return;
                }
                const auto& visible = std::get<Games>(result);
                if (!visible.empty())
                {
                    const auto index =
                        QRandomGenerator::global()->bounded(static_cast<quint32>(visible.size()));
                    OpenGame(visible[index].id);
                }
                else
                {
                    Refresh();
                }
            });
    bar->addWidget(random);

    const auto& latest = games.front();
    if (!latest.last_played.empty())
    {
        auto* hero = new QWidget;
        hero->setObjectName("header");
        auto* row = new QHBoxLayout(hero);
        row->setContentsMargins(18, 16, 24, 16);
        row->setSpacing(20);
        auto* art = new QPushButton;
        const auto cover = ScaledCover(directory_, latest, QSize(160, 160));
        art->setIcon(QIcon(cover));
        art->setIconSize(cover.size());
        art->setStyleSheet("border: none; padding: 0;");
        art->setCursor(Qt::PointingHandCursor);
        art->setAccessibleName(Ui("打开作品主页", "Open game page", "作品ページを開く"));
        connect(art, &QPushButton::clicked, this,
                [this, id = latest.id]
                {
                    OpenGamePage(id);
                });
        row->addWidget(art);
        auto* info = new QVBoxLayout;
        auto* name = Heading(Title(latest));
        name->setToolTip(Qt::convertFromPlainText(Title(latest)));
        name->setWordWrap(true);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        info->addWidget(name);
        const auto date = QDateTime::fromString(QString::fromStdString(latest.last_played), Qt::ISODateWithMs)
                              .toLocalTime();
        auto* time = new QLabel(date.toString("yyyy-MM-dd  hh:mm"));
        time->setObjectName("caption");
        info->addWidget(time);
#ifdef Q_OS_WIN
        auto* resume = new QPushButton(Ui("继续游玩", "Continue playing", "続きをプレイ"));
        resume->setObjectName("primary");
        resume->setMinimumWidth(146);
        connect(resume, &QPushButton::clicked, this,
                [this, id = latest.id]
                {
                    ResumeGame(id);
                });
        info->addWidget(resume, 0, Qt::AlignLeft);
#endif
        row->addLayout(info, 1);
        column->addWidget(hero);
    }

    auto* sections = new QHBoxLayout;
    sections->setSpacing(22);
    const auto section = [&](const char* title, const Games& entries, bool recent)
    {
        auto* group = new QVBoxLayout;
        group->setSpacing(9);
        group->addWidget(Heading(title));
        for (const auto& game : entries)
        {
            if (group->count() > 5 || (recent && game.last_played.empty()))
            {
                break;
            }
            auto* open = new QPushButton;
            open->setObjectName("homeGame");
            open->setStyleSheet("text-align: left; padding: 6px 12px;");
            open->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            open->setIcon(QIcon(ScaledCover(directory_, game, ThumbnailSize)));
            open->setIconSize(QSize(40, 52));
            open->setText(Title(game).replace("&", "&&"));
            open->setToolTip(Qt::convertFromPlainText(Title(game)));
            connect(open, &QPushButton::clicked, this,
                    [this, id = game.id]
                    {
                        OpenGamePage(id);
                    });
            group->addWidget(open);
        }
        if (group->count() == 1)
        {
            group->addWidget(
                new QLabel(Ui("还没有游玩记录", "No play history yet", "プレイ履歴はありません")));
        }
        group->addStretch();
        sections->addLayout(group, 1);
    };
    section(Ui("最近游玩", "Recently played", "最近プレイ"), games, true);
    section(Ui("最近添加", "Recently added", "最近追加"), std::get<Games>(added), false);
    column->addLayout(sections);
    column->addStretch();
}

void LibraryWindow::OpenGame(const std::string& id)
{
    collection_.clear();
    developer_.clear();
    ClearFilters();
    Refresh(id);
}

#ifdef Q_OS_WIN
void LibraryWindow::ResumeGame(const std::string& id)
{
    OpenGame(id);
    // 展示期间作品可能已被移除或隐藏，不能继续启动刷新后自动选中的另一部作品。
    if (!Current() || Current()->id != id)
    {
        return;
    }
    const auto history = Playtime(library_.File()).List(id);
    if (const auto* error = std::get_if<Error>(&history))
    {
        Report(*error);
        return;
    }
    const auto& sessions = std::get<Sessions>(history);
    if (sessions.empty())
    {
        return;
    }
    const auto& last = sessions.front();
    const auto edition = QString::fromStdString(last.edition_id);
    const auto index = programs_->findData(QString::fromStdString(last.installation_id));
    if (index >= 0 && programs_->itemData(index, editionRole) == edition)
    {
        programs_->setCurrentIndex(index);
    }
    else
    {
        // 同步来的会话和已解绑的程序没有本机提示，不能沿用其他版本的上次选择。
        const auto version = programs_->findData(edition, editionRole);
        if (version >= 0 && !programs_->itemData(version).isValid())
        {
            programs_->setCurrentIndex(version);
            EditGame(Action::Install);
            return;
        }
        if (programs_->count() > 1 || version < 0)
        {
            programs_->setCurrentIndex(-1);
            programs_->showPopup();
            return;
        }
    }
    if (!QFileInfo(programs_->currentData(Qt::ToolTipRole).toString()).isFile())
    {
        RelocateProgram();
        return;
    }
    StartGame();
}
#endif
