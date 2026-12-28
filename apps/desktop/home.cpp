#include "banner.hpp"
#include "library_window.hpp"

#include "application/sessions.hpp"
#include "application/statistics.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "components/widgets.hpp"
#include "history.hpp"
#include "ui.hpp"
#include <QGridLayout>
#include <QListWidget>
#include <QTimer>

#include <QComboBox>
#include <QFileInfo>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QTextDocument>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>

namespace
{
using namespace atri;

QString Title(const Game& game)
{
    return QString::fromStdString(game.display_title.empty() ? game.title : game.display_title);
}

class HomeGameButton final : public QPushButton
{
  public:
    explicit HomeGameButton(const QString& title = {}) : title_(title)
    {
        setAccessibleName(title);
        const auto hint =
            Ui("双击进入作品主页", "Double-click to open the game page", "ダブルクリックで作品ページを開く");
        setToolTip(title.isEmpty() ? QString(hint) : Qt::convertFromPlainText(title + "\n" + hint));
    }

  private:
    // 只拦截鼠标单击，保留键盘激活和“作品主页”按钮的点击操作。
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton)
        {
            setFocus(Qt::MouseFocusReason);
            event->accept();
            return;
        }
        QPushButton::mousePressEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier)
        {
            event->accept();
            click();
        }
    }

    void resizeEvent(QResizeEvent* event) override
    {
        QPushButton::resizeEvent(event);
        if (title_.isEmpty())
        {
            return;
        }
        const int available = qMax(0, width() - iconSize().width() - 36);
        setText(fontMetrics().elidedText(title_, Qt::ElideRight, available).replace("&", "&&"));
    }

    const QString title_;
};

// 依照年度统计拆分跨午夜的会话。年初的周可能同时覆盖两份年报。
std::pair<qint64, qint64> WeekTotals(const Library& library, int offset)
{
    const auto date = QDateTime::currentDateTimeUtc().addSecs(offset * 60).date();
    const auto monday = date.addDays(1 - date.dayOfWeek());
    std::pair<qint64, qint64> totals;
    for (int year = monday.year(); year <= date.year(); ++year)
    {
        YearFilter query;
        query.offsetMinutes = offset;
        query.year = year;
        auto result = Statistics(library, query);
        if (const auto* report = std::get_if<nlohmann::json>(&result))
        {
            const auto& days = report->at("days");
            for (auto day = monday; day <= date; day = day.addDays(1))
            {
                const auto seconds = days.value(day.toString(Qt::ISODate).toStdString(), qint64(0));
                totals.second += seconds;
                if (day == date)
                {
                    totals.first += seconds;
                }
            }
        }
        else
        {
            return {-1, -1};
        }
    }
    return totals;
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
    const auto played =
        library_.List("", "", settings_.value("primary").toString().toStdString(),
                      settings_.value("secondary").toString().toStdString(), LibraryView("-last_played"));
    if (const auto* error = std::get_if<Error>(&played))
    {
        Report(*error);
        return;
    }
    const auto& games = std::get<Games>(played);
    if (games.empty())
    {
        auto* add = new QPushButton(Symbol(Glyph::Plus, true),
                                    Ui("添加第一部作品", "Add your first game", "最初の作品を追加"));
        add->setObjectName("primary");
        SetRole(*add, desktop::ButtonRole::Primary);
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
            desktop::Button(Ui("从数据库备份恢复…", "Restore database backup…", "データベースの復元…"), {},
                            desktop::ButtonRole::Link);
        connect(restore, &QPushButton::clicked, this,
                [this]
                {
                    ManageBackups(this, library_.File());
                });
        column->addStretch();
        column->addWidget(desktop::Label(Ui("欢迎使用 ATRIBOX", "Welcome to ATRIBOX", "ATRIBOX へようこそ"),
                                         desktop::TextRole::Heading),
                          0, Qt::AlignCenter);
        column->addWidget(new QLabel(Ui("拖入游戏程序或文件夹，或选择下方操作。",
                                        "Drop a program or folder here, or choose an action below.",
                                        "プログラムやフォルダーをドロップするか、下の操作を選択します。")),
                          0, Qt::AlignCenter);
        auto* actions = new QHBoxLayout;
        actions->addStretch();
        actions->addWidget(add);
        actions->addWidget(scan);
        auto* steam = new QPushButton(Ui("导入 Steam…", "Import Steam…", "Steam から追加…"));
        connect(steam, &QPushButton::clicked, this,
                [this]
                {
                    Scan({}, true);
                });
        actions->addWidget(steam);
        actions->addStretch();
        column->addLayout(actions);
        column->addWidget(restore, 0, Qt::AlignCenter);
        column->addStretch();
        return;
    }

    constexpr std::size_t limit = 5;
    const auto enabled = [this](const char* key)
    {
        return settings_.value(QString("home/") + key, true).toBool();
    };
    std::vector<const Game*> recent, added, favorites;
    added.reserve(games.size());
    std::int64_t seconds = 0;
    for (const auto& game : games)
    {
        seconds += game.play_seconds;
        if (!game.last_played.empty() && recent.size() < limit)
        {
            recent.push_back(&game);
        }
        if (favorites.size() < limit && !collections_.empty() && collections_.front().Contains(game.id))
        {
            favorites.push_back(&game);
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
    bar->addWidget(desktop::Label(Ui("首页", "Home", "ホーム"), desktop::TextRole::Heading));
    bar->addStretch();
    auto* random = new QPushButton(Ui("随机挑选", "Pick a game", "ランダムに選ぶ"));
    random->setObjectName("randomGame");
    const auto index = QRandomGenerator::global()->bounded(static_cast<quint32>(games.size()));
    connect(random, &QPushButton::clicked, this,
            [this, id = games[index].id]
            {
                OpenGame(id);
            });
    random->setVisible(enabled("random"));
    bar->addWidget(random);
    column->addLayout(bar);

    if (enabled("stats"))
    {
        auto* totals = new QHBoxLayout;
        const auto metric = [totals](const char* text, const QString& value)
        {
            auto* card = new QWidget;
            card->setObjectName("metric");
            auto* layout = new QVBoxLayout(card);
            layout->setContentsMargins(14, 10, 14, 10);
            layout->addWidget(desktop::Label(text));
            auto* number = desktop::Label(value, desktop::TextRole::Metric);
            layout->addWidget(number);
            totals->addWidget(card, 1);
            return number;
        };
        metric(Ui("作品总数", "Games", "作品数"), QString::number(games.size()));
        metric(Ui("累计时长", "Play time", "累計"), history::Duration(seconds));
        auto* today = metric(Ui("今日", "Today", "今日"), "—");
        auto* week = metric(Ui("本周", "This week", "今週"), "—");
        const int offset =
            settings_.value("offset", QDateTime::currentDateTime().offsetFromUtc() / 60).toInt();
        RunAsync(
            *page,
            [library = library_, offset]
            {
                return WeekTotals(library, offset);
            },
            [today, week](const std::pair<qint64, qint64>& result)
            {
                if (result.first >= 0)
                {
                    today->setText(history::Duration(result.first));
                    week->setText(history::Duration(result.second));
                }
            });
        column->addLayout(totals);
    }

    if (!recent.empty())
    {
        auto* hero = new desktop::Banner;
        hero->setObjectName("continuePlaying");
        auto* row = new QHBoxLayout(hero);
        row->setContentsMargins(20, 18, 24, 18);
        row->setSpacing(22);
        auto* art = new HomeGameButton;
        art->setStyleSheet("border:none; padding:0; background:transparent;");
        art->setCursor(Qt::PointingHandCursor);
        art->setAccessibleName(Ui("打开作品主页", "Game page", "作品ページ"));
        row->addWidget(art);
        auto* info = new QVBoxLayout;
        auto* choice = new QComboBox;
        choice->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        choice->setAccessibleName(Ui("切换最近游玩", "Choose a recent game", "最近の作品を選択"));
        auto entries = std::make_shared<Games>();
        for (const auto* game : recent)
        {
            entries->push_back(*game);
            choice->addItem(Title(*game), QString::fromStdString(game->id));
        }
        info->addWidget(choice);
        choice->setVisible(recent.size() > 1);
        auto* name = desktop::Label({}, desktop::TextRole::Heading);
        name->setWordWrap(true);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        info->addWidget(name);
        auto* subtitle = new QLabel;
        subtitle->setTextFormat(Qt::PlainText);
        subtitle->setWordWrap(true);
        info->addWidget(subtitle);
        auto* time = desktop::Caption();
        info->addWidget(time);
        auto* actions = new QHBoxLayout;
        auto* resume = desktop::Button({}, "primary", desktop::ButtonRole::Primary);
        resume->setMinimumHeight(42);
        actions->addWidget(resume);
        auto* open = new QPushButton(Ui("作品主页", "Game page", "作品ページ"));
        actions->addWidget(open);
        actions->addStretch();
        info->addLayout(actions);
        row->addLayout(info, 1);
        column->addWidget(hero);
        const auto running = [this, entries, choice, resume]
        {
            const auto& game = entries->at(choice->currentIndex());
            bool active = false;
            for (const auto& edition : game.editions)
            {
                for (const auto& instance : edition.installations)
                {
                    const auto result = GameState(library_, instance.id);
                    const auto* state = std::get_if<RunState>(&result);
                    active |= state && *state == RunState::Running;
                }
            }
            resume->setText(active ? Ui("运行中", "Running", "プレイ中")
                                   : Ui("继续游玩", "Continue playing", "続きをプレイ"));
        };
        const auto render = [this, entries, choice, name, subtitle, art, time, hero, running]
        {
            const auto& game = entries->at(choice->currentIndex());
            name->setText(Title(game));
            subtitle->setText(QString::fromStdString(game.subtitle));
            subtitle->setVisible(!game.subtitle.empty());
            const auto image = ScaledCover(directory_, game, QSize(156, 184));
            art->setIcon(image);
            art->setIconSize(image.size());
            if (settings_.value("home/background", true).toBool())
            {
                hero->SetBackdrop(directory_, QString::fromStdString(game.id), settings_, image);
            }
            time->setText(QString(Ui("上次游玩 %1    ·    累计 %2", "Last played %1    ·    Total %2",
                                     "最終プレイ %1    ·    合計 %2"))
                              .arg(history::Time(game.last_played), history::Duration(game.play_seconds)));
            running();
        };
        render();
        connect(choice, &QComboBox::currentIndexChanged, hero, render);
        connect(art, &QPushButton::clicked, hero,
                [this, choice]
                {
                    OpenGamePage(choice->currentData().toString().toStdString());
                });
        connect(open, &QPushButton::clicked, art, &QPushButton::click);
        connect(resume, &QPushButton::clicked, hero,
                [this, choice]
                {
                    ResumeGame(choice->currentData().toString().toStdString());
                });
        auto* poll = new QTimer(hero);
        connect(poll, &QTimer::timeout, hero,
                [hero, running]
                {
                    if (hero->isVisible())
                    {
                        running();
                    }
                });
        poll->start(3000);
    }

    auto* sections = new QHBoxLayout;
    sections->setSpacing(22);
    const auto section = [&](const char* title, const std::vector<const Game*>& entries)
    {
        auto* group = new QVBoxLayout;
        group->setSpacing(9);
        group->addWidget(desktop::Label(title, desktop::TextRole::Heading));
        for (const auto* entry : entries)
        {
            const auto& game = *entry;
            auto* open = new HomeGameButton(Title(game));
            open->setObjectName("homeGame");
            open->setStyleSheet("text-align: left; padding: 6px 12px;");
            open->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            open->setIcon(QIcon(ScaledCover(directory_, game, ThumbnailSize)));
            open->setIconSize(QSize(40, 52));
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
    if (enabled("added"))
    {
        section(Ui("最近添加", "Recently added", "最近追加"), added);
    }
    if (enabled("activity") && !recent.empty())
    {
        auto* activity = new QWidget;
        auto* events = new QVBoxLayout(activity);
        events->setContentsMargins(0, 0, 0, 0);
        events->addWidget(desktop::Label(Ui("最近活动", "Recent activity", "最近のアクティビティ"),
                                         desktop::TextRole::Heading));
        for (const auto* game : recent)
        {
            auto* event = new QLabel(Title(*game) + "\n" + history::Time(game->last_played));
            event->setTextFormat(Qt::PlainText);
            event->setToolTip(Qt::convertFromPlainText(event->text()));
            event->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            event->setMinimumHeight(62);
            events->addWidget(event);
        }
        events->addStretch();
        sections->addWidget(activity, 1);
        activity->setVisible(home_->width() >= 960);
        activity->setObjectName("recentActivity");
    }
    column->addLayout(sections);
    if (enabled("random") || (enabled("favorites") && !favorites.empty()))
    {
        sections = new QHBoxLayout;
        if (enabled("random"))
        {
            section(Ui("随机推荐", "Discover", "おすすめ"), {&games[index]});
        }
        if (enabled("favorites") && !favorites.empty())
        {
            section(Ui("收藏作品", "Favorites", "お気に入り"), favorites);
        }
        column->addLayout(sections);
    }
    column->addStretch();
}

void LibraryWindow::OpenGame(const std::string& id)
{
    collection_.clear();
    developer_.clear();
    ClearFilters();
    Refresh(id);
}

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
