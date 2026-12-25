#include "library_window.hpp"

#include "application/sessions.hpp"
#include "artwork.hpp"
#include "history.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QFileInfo>
#include <QLabel>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QTextDocument>
#include <QVBoxLayout>
#include <algorithm>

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
    const auto played = library_.List("", "", settings_.value("primary").toString().toStdString(), "",
                                      LibraryView("-last_played"));
    if (const auto* error = std::get_if<Error>(&played))
    {
        Report(*error);
        return;
    }
    const auto& games = std::get<Games>(played);
    if (games.empty())
    {
        auto* add = new QPushButton(Symbol(*this, Glyph::Plus),
                                    Ui("添加第一部作品", "Add your first game", "最初の作品を追加"));
        add->setObjectName("primary");
        connect(add, &QPushButton::clicked, this,
                [this]
                {
                    AddGame();
                });
        auto* scan = new QPushButton(Ui("扫描游戏库…", "Scan library…", "ライブラリをスキャン…"));
        connect(scan, &QPushButton::clicked, this,
                [this]
                {
                    Scan({});
                });
        auto* restore =
            new QPushButton(Ui("从数据库备份恢复…", "Restore database backup…", "データベースの復元…"));
        restore->setObjectName("link");
        connect(restore, &QPushButton::clicked, this,
                [this]
                {
                    ManageBackups(this, library_.File());
                });
        column->addStretch();
        column->addWidget(Heading(Ui("欢迎使用 ATRIBOX", "Welcome to ATRIBOX", "ATRIBOX へようこそ")), 0,
                          Qt::AlignCenter);
        column->addWidget(new QLabel(Ui("拖入游戏程序或文件夹，或选择下方操作。",
                                        "Drop a program or folder here, or choose an action below.",
                                        "プログラムやフォルダーをドロップするか、下の操作を選択します。")),
                          0, Qt::AlignCenter);
        auto* actions = new QHBoxLayout;
        actions->addStretch();
        actions->addWidget(add);
        actions->addWidget(scan);
        actions->addStretch();
        column->addLayout(actions);
        column->addWidget(restore, 0, Qt::AlignCenter);
        column->addStretch();
        return;
    }

    constexpr std::size_t limit = 5;
    std::vector<const Game*> recent, added;
    added.reserve(games.size());
    std::int64_t seconds = 0;
    for (const auto& game : games)
    {
        seconds += game.play_seconds;
        if (!game.last_played.empty() && recent.size() < limit)
        {
            recent.push_back(&game);
        }
        added.push_back(&game);
    }
    // 同一份可见清单只需取建档时间前五项。时间相同按 ID 排列，与游戏库一致。
    const auto count = std::min(limit, games.size());
    std::partial_sort(added.begin(), added.begin() + count, added.end(),
                      [](const Game* a, const Game* b)
                      {
                          return a->created_at == b->created_at ? a->id < b->id
                                                                : a->created_at > b->created_at;
                      });
    added.resize(count);
    auto* bar = new QHBoxLayout;
    bar->addWidget(Heading(Ui("首页", "Home", "ホーム")));
    bar->addSpacing(12);
    auto* summary = new QLabel(
        QString(Ui("%1 部作品    ·    累计时长 %2",
                   games.size() == 1 ? "%1 game    ·    Play time %2" : "%1 games    ·    Play time %2",
                   "%1 作品    ·    合計 %2"))
            .arg(games.size())
            .arg(history::Duration(seconds)));
    summary->setObjectName("caption");
    bar->addWidget(summary);
    bar->addStretch();
    auto* random = new QPushButton(Ui("随机挑选", "Pick a game", "ランダムに選ぶ"));
    random->setObjectName("randomGame");
    const auto index = QRandomGenerator::global()->bounded(static_cast<quint32>(games.size()));
    connect(random, &QPushButton::clicked, this,
            [this, id = games[index].id]
            {
                OpenGame(id);
            });
    bar->addWidget(random);
    column->addLayout(bar);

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
        auto* time =
            new QLabel(QString(Ui("上次游玩 %1    ·    累计时长 %2", "Last played %1    ·    Play time %2",
                                  "最終プレイ %1    ·    合計 %2"))
                           .arg(history::Time(latest.last_played), history::Duration(latest.play_seconds)));
        time->setWordWrap(true);
        time->setObjectName("caption");
        info->addWidget(time);
        auto* actions = new QHBoxLayout;
#ifdef Q_OS_WIN
        auto* resume = new QPushButton(Ui("继续游玩", "Continue playing", "続きをプレイ"));
        resume->setObjectName("primary");
        resume->setMinimumWidth(146);
        connect(resume, &QPushButton::clicked, this,
                [this, id = latest.id]
                {
                    ResumeGame(id);
                });
        actions->addWidget(resume);
#endif
        auto* details = new QPushButton(Ui("作品主页", "Game page", "作品ページ"));
        connect(details, &QPushButton::clicked, art, &QPushButton::click);
        actions->addWidget(details);
        actions->addStretch();
        info->addLayout(actions);
        row->addLayout(info, 1);
        column->addWidget(hero);
    }

    auto* sections = new QHBoxLayout;
    sections->setSpacing(22);
    const auto section = [&](const char* title, const std::vector<const Game*>& entries)
    {
        auto* group = new QVBoxLayout;
        group->setSpacing(9);
        group->addWidget(Heading(title));
        for (const auto* entry : entries)
        {
            const auto& game = *entry;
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
        group->addStretch();
        sections->addLayout(group, 1);
    };
    if (!recent.empty())
    {
        section(Ui("最近游玩", "Recently played", "最近プレイ"), recent);
    }
    section(Ui("最近添加", "Recently added", "最近追加"), added);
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
            launchOptions_->click();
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
