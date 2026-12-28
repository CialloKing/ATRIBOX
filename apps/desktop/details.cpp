#include "application/journal.hpp"
#include "application/presets.hpp"
#include "artwork.hpp"
#include "game_list.hpp"
#include "history.hpp"
#include "library_window.hpp"
#ifdef Q_OS_WIN
#include "login.hpp"
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QStandardPaths>
#endif
#include "components/motion.hpp"
#include "theme.hpp"
#include "ui.hpp"
#include "widgets.hpp"
#include <QButtonGroup>
#include <QComboBox>
#include <QDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QTabWidget>
#include <QTextDocument>
#include <QToolButton>
#include <QVBoxLayout>

using namespace atri;
using namespace desktop;
namespace
{
// 按钮只是操作的一个入口，收起详情时菜单和命令面板仍使用同一份状态。
QPushButton* ActionButton(QAction* action)
{
    auto* button = Button(action->text(), "link");
    const auto update = [action, button]
    {
        button->setEnabled(action->isEnabled());
        button->setText(action->text());
        button->setIcon(action->icon());
    };
    QObject::connect(action, &QAction::changed, button, update);
    QObject::connect(button, &QPushButton::clicked, action, &QAction::trigger);
    update();
    return button;
}

#ifdef Q_OS_WIN
QString CreateArgumentPreset(QWidget& parent, const LaunchPresets& presets, std::int64_t revision)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle(Ui("新建启动参数方案", "New launch preset", "起動引数の設定を追加"));
    auto* form = new QFormLayout(&dialog);
    QLineEdit name;
    form->addRow(Ui("方案名称", "Preset name", "設定名"), &name);
    QPlainTextEdit arguments;
    arguments.setPlaceholderText(Ui("每行一个参数，含空格时无需加引号。",
                                    "One argument per line. Spaces need no quotes.",
                                    "引数は一行に一つ。空白の引用符は不要です。"));
    form->addRow(Ui("启动参数", "Arguments", "起動引数"), &arguments);
    auto* hint = Label(Ui(
        "参数保存在本机，请勿填写密码或令牌。首次启动前仍需审阅并信任方案。",
        "Arguments are stored locally. Do not enter secrets. Review and trust the preset before first use.",
        "引数は端末に保存されます。秘密情報を入力しないでください。初回起動前に確認が必要です。"));
    hint->setWordWrap(true);
    form->addRow(hint);
    QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(&buttons);
    QString selected;
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog,
                     [&]
                     {
                         // 每行直接对应一个参数，禁止按 shell 命令二次解释。保存不会信任、覆盖或执行方案。
                         LaunchPresets::Json definition;
                         definition["name"] = name.text().trimmed().toStdString();
                         auto& args = definition["arguments"] = LaunchPresets::Json::array();
                         for (const auto& arg : arguments.toPlainText().split('\n', Qt::SkipEmptyParts))
                         {
                             args.push_back(arg.toStdString());
                         }
                         const auto result = presets.Import(definition, revision);
                         if (const auto* error = std::get_if<Error>(&result))
                         {
                             hint->setText(ErrorText(*error));
                             return;
                         }
                         selected = Text(std::get<LaunchPresets::Json>(result).at("id"));
                         dialog.accept();
                     });
    dialog.resize(460, 320);
    dialog.exec();
    return selected;
}
#endif
} // namespace
class LibraryWindow::DetailCover final : public QWidget
{
  public:
    void SetImage(const QPixmap& image)
    {
        image_ = image;
        motion::Animate(*this, 150, image.isNull() ? 1.0 : 0.35, 1.0,
                        [this](double value)
                        {
                            opacity_ = value;
                            update();
                        });
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setOpacity(opacity_);
        painter.drawPixmap(0, 0, image_);
    }

  private:
    QPixmap image_;
    double opacity_ = 1.0;
};

void LibraryWindow::LayoutDetails()
{
    const bool page = !pageGame_.empty();
    const bool split = items_->Compact();
    // 主页复用同一组作品操作。隐藏浏览区时保留筛选、选中项和滚动位置。
    browser_->setVisible(!page);
    pageButton_->setIcon(page ? Symbol(Glyph::Back) : QIcon());
    pageButton_->setText(page ? Ui("返回", "Back", "戻る") : Ui("作品主页", "Game page", "作品ページ"));
    art_->setToolTip(page ? QString()
                          : Ui("双击进入作品主页", "Double-click to open the game page",
                               "ダブルクリックで作品ページを開く"));
    detailBody_->setDirection(page ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    detailBody_->setSpacing(page ? 24 : 10);
    const int inset = page ? 16 : 0;
    detailBody_->setContentsMargins(inset, inset, inset, inset);
    panes_->setHandleWidth(split ? 6 : 0);
    panes_->handle(1)->setEnabled(split);
    details_->setMaximumWidth(page || split ? QWIDGETSIZE_MAX : 316);
    title_->setWordWrap(page || split);
    subtitle_->setWordWrap(page || split);
    const auto alignment = page ? Qt::AlignLeft | Qt::AlignVCenter : Qt::AlignCenter;
    title_->setAlignment(alignment);
    subtitle_->setAlignment(alignment);
    art_->setFixedSize(page ? 204 : 260, page ? 272 : split ? 200 : 160);
    details_->verticalScrollBar()->setValue(0);
    if (page)
    {
        return;
    }
    if (!split || !panes_->restoreState(settings_.value("split/widths").toByteArray()))
    {
        panes_->setSizes(QList<int>() << 520 << (split ? 460 : 316));
    }
}

void LibraryWindow::ShowGamePage(const QString& id)
{
    // 仅从启动时加载的可见列表中选择，隐藏、移出或不存在的作品使用同一提示。
    for (int i = 0; i < items_->count(); ++i)
    {
        if (items_->item(i)->data(Qt::UserRole).toString() == id)
        {
            items_->setCurrentRow(i);
            OpenGamePage();
            return;
        }
    }
    Notify(*this, Ui("此作品不可用", "Game unavailable", "作品を開けません"));
}

void LibraryWindow::OpenGamePage(const std::string& homeGame)
{
    if (!homeGame.empty())
    {
        OpenGame(homeGame);
    }
    const auto* game = Current();
    if (!game || (!homeGame.empty() && game->id != homeGame))
    {
        return;
    }
    if (std::holds_alternative<Error>(library_.Show(game->id, game->revision)))
    {
        Refresh();
        return;
    }
    pageGame_ = game->id;
    pageFromHome_ = !homeGame.empty();
    ShowDetails();
    pageButton_->setFocus(Qt::OtherFocusReason);
}

QScrollArea* LibraryWindow::Details()
{
    auto* scroll = new QScrollArea;
    scroll->setObjectName("gameDetails");
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFixedWidth(316);
    auto* panel = new QWidget;
    panel->setObjectName("panel");
    scroll->setWidget(panel);
    auto* outer = new QVBoxLayout(panel);
    outer->setContentsMargins(23, 22, 23, 22);
    outer->setSpacing(10);
    auto* actions = new QHBoxLayout;
    pageButton_ = Button("", "gamePage");
    pageButton_->setProperty("command", "ui.gamePage");
    actions->addWidget(pageButton_);
    connect(pageButton_, &QPushButton::clicked, this,
            [this]
            {
                if (pageGame_.empty())
                {
                    OpenGamePage();
                }
                else if (pageFromHome_)
                {
                    pageGame_.clear();
                    ShowDetails();
                    Back();
                }
                else
                {
                    const int position = items_->verticalScrollBar()->value();
                    pageGame_.clear();
                    ShowDetails();
                    items_->setFocus(Qt::ShortcutFocusReason);
                    // QSplitter 重新展开列表时会重排网格，先恢复滚动范围再定位。
                    items_->doItemsLayout();
                    items_->verticalScrollBar()->setValue(position);
                    items_->scrollToItem(items_->currentItem());
                }
            });
    actions->addStretch();
    auto* more = Button("", "link");
    more->setIcon(Symbol(Glyph::More));
    more->setAccessibleName(Ui("更多作品操作", "More actions", "その他の操作"));
    more->setToolTip(more->accessibleName());
    auto* cover = Button(Ui("封面…", "Cover…", "表紙…"), "editCover");
    cover->setAccessibleName(Ui("更换或裁剪封面", "Change or crop cover", "表紙の変更・切り抜き"));
    actions->addWidget(cover);
    connect(cover, &QPushButton::clicked, this, &LibraryWindow::ChooseCover);
    actions->addWidget(more);
    outer->addLayout(actions);
    auto* menu = new QMenu(panel);
    gameMenu_ = menu;
    launch_ = menu->addAction(QString(), this,
                              [this]
                              {
                                  StartGame();
                              });
    launch_->setObjectName("game.launch");
    launchMenu_ = menu->addMenu(Ui("启动方式", "Launch options", "起動方法"));
    connect(launchMenu_, &QMenu::aboutToShow, this, &LibraryWindow::PopulateLaunchMenu);
    menu->addAction(Ui("打开存档目录", "Open save folder", "セーブ先を開く"), this,
                    &LibraryWindow::OpenSaveFolder)
        ->setObjectName("ui.saveFolder");
    menu->addAction(Ui("打开游戏目录", "Open game folder", "ゲームフォルダーを開く"), this,
                    &LibraryWindow::OpenGameFolder)
        ->setObjectName("ui.gameFolder");
    favorite_ = menu->addAction(QString(), this,
                                [this]
                                {
                                    if (Current() && !collections_.empty())
                                    {
                                        SetMember("favorites", !collections_.front().Contains(Current()->id));
                                    }
                                });
    favorite_->setObjectName("ui.favorite");
    auto* membership =
        menu->addAction(Ui("分类…", "Collections…", "分類…"), this, &LibraryWindow::Membership);
    membership->setObjectName("ui.collections");
    menu->addSeparator();
    auto* saves = menu->addAction(Ui("存档与快照", "Saves", "セーブ"), this,
                                  [this]
                                  {
                                      ShowSaves();
                                  });
    saves->setObjectName("save.list");
    auto* journal = menu->addMenu(Ui("记录与截图", "Journal", "記録・スクリーンショット"));
    auto* sessions = journal->addAction(Ui("游玩记录与计时", "Play history", "プレイ履歴"), this,
                                        &LibraryWindow::ShowSessions);
    sessions->setObjectName("session.list");
    review_ = journal->addAction(QString(), this, &LibraryWindow::EditReview);
    review_->setObjectName("review.show");
    auto* routes = journal->addAction(Ui("路线与笔记", "Routes and notes", "ルート・メモ"), this,
                                      &LibraryWindow::ShowJournal);
    routes->setObjectName("route.list");
    auto* gallery = journal->addAction(Ui("截图", "Screenshots", "スクリーンショット"), this,
                                       [this]
                                       {
                                           ShowGallery();
                                       });
    gallery->setObjectName("screenshot.list");
    menu->addSeparator();
    auto* info = menu->addMenu(Ui("资料与封面", "Metadata and cover", "作品情報と表紙"));
    auto* blur = info->addAction(Ui("模糊此作品封面", "Blur this cover", "この表紙をぼかす"));
    blur->setCheckable(true);
    connect(info, &QMenu::aboutToShow, this,
            [this, blur]
            {
                blur->setChecked(Current() && settings_.value("blur/" + Text(Current()->id), false).toBool());
            });
    connect(blur, &QAction::triggered, this,
            [this](bool checked)
            {
                if (const auto* game = Current())
                {
                    const auto id = Text(game->id);
                    settings_.setValue("blur/" + id, checked);
                    InvalidateCover(CoverPath(directory_, id));
                    Refresh("", true);
                }
            });
    info->addAction(Ui("补全资料…", "Fill metadata…", "資料補完…"), this,
                    [this]
                    {
                        FillMetadata(true);
                    })
        ->setObjectName("ui.fillSelected");
    info->addAction(Ui("作品资料与来源…", "Metadata and sources…", "作品情報と取得元…"), this,
                    &LibraryWindow::EditMetadata)
        ->setObjectName("metadata.show");
    info->addAction(Ui("角色与声优…", "Characters and cast…", "キャラクターと声優…"), this,
                    &LibraryWindow::ShowCast)
        ->setObjectName("ui.cast");
    info->addAction(Ui("预览封面", "Preview cover", "表紙のプレビュー"), this, &LibraryWindow::PreviewCover)
        ->setObjectName("ui.preview");
    info->addAction(Ui("更换或裁剪封面…", "Change or crop cover…", "表紙の変更・切り抜き…"), this,
                    &LibraryWindow::ChooseCover)
        ->setObjectName("ui.cover");
    info->addAction(Ui("编辑作品", "Edit game", "作品の編集"), this,
                    [this]()
                    {
                        EditGame(Action::Edit);
                    })
        ->setObjectName("game.update");
    auto* manage = menu->addMenu(Ui("更多操作", "More actions", "その他の操作"));
    auto* programs = manage->addMenu(Ui("管理程序", "Manage programs", "プログラムの管理"));
    programs
        ->addAction(Ui("重新定位所选程序…", "Locate program…", "プログラムの再指定…"), this,
                    &LibraryWindow::RelocateProgram)
        ->setObjectName("game.relocate");
    programs
        ->addAction(Ui("解绑所选程序…", "Unlink program…", "プログラムの登録解除…"), this,
                    &LibraryWindow::UnlinkProgram)
        ->setObjectName("game.unlink");
#ifdef _WIN32
    programs
        ->addAction(Ui("卸载本机游戏…", "Uninstall locally…", "この端末からアンインストール…"), this,
                    &LibraryWindow::UninstallProgram)
        ->setObjectName("game.uninstall");
#endif
    programs
        ->addAction(Ui("关联程序", "Link program", "プログラムの登録"), this,
                    [this]()
                    {
                        EditGame(Action::Install);
                    })
        ->setObjectName("game.install");
#ifdef Q_OS_WIN
    manage
        ->addAction(
            Ui("创建作品主页快捷方式…", "Create game page shortcut…", "作品ページのショートカット…"), this,
            [this]
            {
                if (!Current())
                {
                    return;
                }
                const auto id = Current()->id;
                const auto folder = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
                const auto name = folder + "/ATRIBOX-" + Text(id).left(8) + ".lnk";
                const auto path = QFileDialog::getSaveFileName(this, brandName, name, "Windows (*.lnk)");
                if (path.isEmpty())
                {
                    return;
                }
                if (std::holds_alternative<Game>(library_.Show(id)) &&
                    CreateGameShortcut(path, directory_, Text(id)))
                {
                    Notify(*this, Ui("已创建快捷方式", "Shortcut created", "ショートカットを作成しました"));
                    return;
                }
                QMessageBox::warning(this, brandName,
                                     Ui("无法创建快捷方式，请使用新的文件名。",
                                        "Cannot create shortcut. Choose a new file name.",
                                        "作成できません。別のファイル名を指定してください。"));
            })
        ->setObjectName("ui.createShortcut");
#endif
    manage->addSeparator();
    manage->addAction(Ui("同步此作品…", "Sync this game…", "この作品を同期…"), this,
                      [this]
                      {
                          OpenSync(true);
                      });
    manage->addAction(Ui("隐藏作品…", "Hide game…", "作品を非表示…"), this, &LibraryWindow::HideGame);
    manage
        ->addAction(Ui("移出游戏库…", "Remove from library…", "ライブラリから外す…"), this,
                    &LibraryWindow::RemoveGame)
        ->setObjectName("game.remove");
    connect(more, &QPushButton::clicked, menu,
            [menu, more]()
            {
                menu->popup(more->mapToGlobal(more->rect().bottomLeft()));
            });
    items_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(items_, &QListWidget::customContextMenuRequested, menu,
            [this, menu](const QPoint& pos)
            {
                if (items_->selectedItems().size() > 1)
                {
                    return;
                }
                if (auto* item = items_->itemAt(pos))
                {
                    items_->setCurrentItem(item);
                    menu->popup(items_->viewport()->mapToGlobal(pos));
                }
            });
    art_ = new DetailCover;
    art_->setObjectName("detailCover");
    auto* hero = new Banner;
    detailBody_ = new QBoxLayout(QBoxLayout::TopToBottom, hero);
    outer->addWidget(hero);
    detailBody_->addWidget(art_, 0, Qt::AlignHCenter | Qt::AlignTop);
    auto* layout = new QVBoxLayout;
    layout->setSpacing(10);
    detailBody_->addLayout(layout, 1);
    title_ = Label("", "title");
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(title_);
    subtitle_ = Label("");
    subtitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(subtitle_);
    programs_ = new QComboBox;
    programs_->setObjectName("installations");
    programs_->setAccessibleName(
        Ui("版本与本机安装实例", "Edition and local installation", "バージョンとインストール先"));
    programs_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    layout->addWidget(programs_);
#ifdef Q_OS_WIN
    auto* presetRow = new QHBoxLayout;
    launchPresets_ = new QComboBox;
    launchPresets_->setObjectName("launchPresets");
    launchPresets_->setAccessibleName(Ui("启动方案", "Launch preset", "起動設定"));
    launchPresets_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    reviewPreset_ = Button(Ui("审阅", "Review", "確認"), "link");
    reviewPreset_->setObjectName("reviewLaunchPreset");
    programs
        ->addAction(Ui("审阅启动方案…", "Review launch preset…", "起動設定の確認…"), reviewPreset_,
                    &QPushButton::click)
        ->setObjectName("ui.reviewLaunch");
    programs
        ->addAction(
            Ui("新建启动参数方案…", "New launch preset…", "起動引数の設定を追加…"), this,
            [this]
            {
                const auto installation = programs_->currentData().toString().toStdString();
                if (!Current() || installation.empty())
                {
                    return;
                }
                const auto preset =
                    CreateArgumentPreset(*this, LaunchPresets(library_, installation), Current()->revision);
                if (!preset.isEmpty() && programs_->currentData().toString().toStdString() == installation)
                {
                    ShowProgram();
                    launchPresets_->setCurrentIndex(launchPresets_->findData(preset));
                    Notify(*this,
                           Ui("已选中新方案，首次启动前请审阅", "Preset selected. Review before launch.",
                              "新規設定を選択しました。起動前に確認してください。"));
                }
            })
        ->setObjectName("ui.launchArguments");
    presetRow->addWidget(launchPresets_, 1);
    presetRow->addWidget(reviewPreset_);
    layout->addLayout(presetRow);
    connect(reviewPreset_, &QPushButton::clicked, this,
            [this]
            {
                ReviewPreset(false);
            });
#endif
    path_ = Label("");
    path_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    primary_ = Button("", "primary");
    primary_->setFixedHeight(42);
    auto* playRow = new QHBoxLayout;
    playRow->setSpacing(2);
    playRow->addWidget(primary_, 1);
    launchOptions_ = Button("", "launchOptions");
    launchOptions_->setAccessibleName(launchMenu_->title());
    launchOptions_->setToolTip(launchMenu_->title());
    launchOptions_->setFixedSize(40, 42);
    playRow->addWidget(launchOptions_);
    layout->addLayout(playRow);
    connect(launchOptions_, &QPushButton::clicked, this,
            [this]
            {
                launchMenu_->popup(launchOptions_->mapToGlobal(launchOptions_->rect().bottomRight()) -
                                   QPoint(launchMenu_->sizeHint().width(), 0));
            });
    connect(primary_, &QPushButton::clicked, this,
            [this]
            {
                if (programs_->currentIndex() < 0)
                {
                    launchOptions_->click();
                }
                else if (programs_->currentData().toString().isEmpty())
                {
                    EditGame(Action::Install);
                }
                else
                {
                    launch_->trigger();
                }
            });
#ifdef Q_OS_WIN
    saveMonitor_ = Button("", "link");
    saveMonitor_->setObjectName("launchSaveMonitor");
    saveMonitor_->hide();
    layout->addWidget(saveMonitor_);
    connect(saveMonitor_, &QPushButton::clicked, this, &LibraryWindow::ReviewSaveMonitor);
#endif
    auto* states = new QHBoxLayout;
    states->setSpacing(6);
    states->addStretch();
    playStatus_ = new QButtonGroup(panel);
    playStatus_->setObjectName("playStatus");
    playStatus_->setExclusive(true);
    for (const auto& status : GameStatuses())
    {
        auto* button = Button(status.name, status.code);
        button->setCheckable(true);
        button->setProperty("playStatus", true);
        playStatus_->addButton(button);
        states->addWidget(button);
    }
    states->addStretch();
    layout->addLayout(states);
    connect(playStatus_, &QButtonGroup::buttonClicked, this,
            [this](QAbstractButton* button)
            {
                ChangePlayStatus(button->objectName());
            });
    auto* divider = new QWidget;
    divider->setObjectName("divider");
    divider->setFixedHeight(1);
    layout->addWidget(divider);
    auto* history = new QHBoxLayout;
    for (auto* action : {sessions, saves})
    {
        auto* button = ActionButton(action);
        button->setObjectName("sideAction");
        history->addWidget(button);
    }
    layout->addLayout(history);
    auto* organize = new QHBoxLayout;
    auto* favorite = ActionButton(favorite_);
    organize->addWidget(favorite);
    organize->addStretch();
    auto* metadata = Button(Ui("资料与来源", "Metadata", "作品情報"), "link");
    metadata->setObjectName("sideAction");
    organize->addWidget(metadata);
    connect(metadata, &QPushButton::clicked, this, &LibraryWindow::EditMetadata);
    auto* member = ActionButton(membership);
    member->setObjectName("sideAction");
    organize->addWidget(member);
    layout->addLayout(organize);
    items_->QuickActions(primary_, favorite, menu);
    detailTabs_ = new QTabWidget;
    detailTabs_->setObjectName("detailTabs");
    detailTabs_->setUsesScrollButtons(true);
    detailTabs_->setMinimumHeight(260);
    outer->addWidget(detailTabs_, 1);
    pageInfo_ = new QWidget;
    detailTabs_->addTab(pageInfo_, Ui("概览", "Overview", "概要"));
    for (auto* label :
         {Ui("角色", "Cast", "キャラクター"), Ui("记录", "History", "履歴"), Ui("存档", "Saves", "セーブ"),
          Ui("笔记", "Notes", "メモ"), Ui("截图", "Screenshots", "画像")})
    {
        detailTabs_->addTab(new QWidget, label);
    }
    connect(detailTabs_, &QTabWidget::currentChanged, this, &LibraryWindow::LoadDetailTab);
    auto* full = new QVBoxLayout(pageInfo_);
    full->setContentsMargins(0, 0, 0, 0);

    pageSummary_ = Label("");
    pageSummary_->setWordWrap(true);
    pageSummary_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(pageSummary_);
    relatedPanel_ = new QWidget(panel);
    relatedLayout_ = new QVBoxLayout(relatedPanel_);
    relatedLayout_->setContentsMargins(0, 0, 0, 0);
    relatedLayout_->setSpacing(2);
    relatedLayout_->addWidget(
        Label(Ui("关联作品 · 点击查看", "Related games · Browse", "関連作品 · クリックして表示"), "caption"));
    relatedPanel_->hide();
    full->addWidget(relatedPanel_);
    full->addWidget(ActionButton(review_), 0, Qt::AlignLeft);
    personal_ = Label("");
    personal_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    full->addWidget(personal_);
    description_ = Label("", "gameDescription");
    description_->setWordWrap(true);
    description_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    description_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    full->addWidget(description_);
    full->addSpacing(12);
    auto* identifiers = Button(Ui("安装路径与标识", "Path and IDs", "パスと ID"), "link");
    identifiers->setCheckable(true);
    full->addWidget(identifiers, 0, Qt::AlignLeft);
    auto* extra = new QWidget;
    extra->hide();
    auto* technical = new QVBoxLayout(extra);
    technical->setContentsMargins(0, 0, 0, 0);
    full->addWidget(extra);
    connect(identifiers, &QPushButton::toggled, extra, &QWidget::setVisible);
    technical->addWidget(path_);
    added_ = Label("");
    full->addWidget(added_);
    full->addStretch();
    identity_ = Label("", "small");
    identity_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    identity_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    technical->addWidget(identity_);
    layout->addStretch();
    connect(programs_, &QComboBox::currentIndexChanged, this,
            [this](int index)
            {
                if (index >= 0 && Current())
                {
                    const auto role = programs_->currentData().isValid() ? Qt::UserRole : editionRole;
                    RememberProgram(Current()->id, programs_->currentData(role).toString().toStdString());
                }
                ShowProgram();
            });
    return scroll;
}

void LibraryWindow::ShowDetails()
{
    const auto* game = Current();
    // 刷新可能移除、隐藏或筛掉原作品，不让主页悄悄切换到列表首项。
    if (!game || game->id != pageGame_)
    {
        pageGame_.clear();
    }
    const bool page = !pageGame_.empty();
    if (browser_->isHidden() != page)
    {
        LayoutDetails();
    }
    UpdateHeader();
    detailTabs_->setVisible(page);
    details_->findChild<QPushButton*>("editCover")->setVisible(!page);
    auto* hero = static_cast<Banner*>(detailBody_->parentWidget());
    hero->Clear();
    for (auto* button : details_->findChildren<QPushButton*>("sideAction"))
    {
        button->setVisible(!page);
    }
    if (!page || detailTabs_->property("game").toString() != Text(pageGame_))
    {
        detailTabs_->setCurrentIndex(0);
        detailTabs_->setProperty("game", Text(pageGame_));
    }
    pageSummary_->clear();
    pageSummary_->hide();
    description_->clear();
    description_->hide();
    const auto selected = items_->selectedItems().size();
    fillSelected_->setEnabled(page_ == Page::Library && selected > 0);
    batch_->setVisible(page_ == Page::Library && selected > 1);
    if (selected > 1)
    {
        selection_->setText(QString(Ui("已选 %1 / %2 部作品", "%1 of %2 selected", "%2 件中 %1 件を選択"))
                                .arg(selected)
                                .arg(items_->count()));
    }
    details_->setVisible(game != nullptr);
    relatedPanel_->setVisible(false);
    for (int index = relatedLayout_->count() - 1; index > 0; --index)
    {
        auto* item = relatedLayout_->takeAt(index);
        delete item->widget();
        delete item;
    }
    personal_->clear();
    personal_->hide();
    review_->setText(Ui("个人评价与笔记…", "My review and notes…", "個人評価とメモ…"));
    if (!game)
    {
        title_->clear();
        title_->setToolTip(QString());
        subtitle_->clear();
        subtitle_->setToolTip(QString());
        static_cast<DetailCover*>(art_)->SetImage(QPixmap());
        programs_->clear();
        path_->clear();
        identity_->clear();
        identity_->setToolTip(QString());
        return;
    }
    const bool saved = !collections_.empty() && collections_.front().Contains(game->id);
    favorite_->setIcon(Symbol(saved ? Glyph::Saved : Glyph::Star));
    favorite_->setText(saved ? Ui("已收藏", "Saved", "お気に入り済") : Ui("收藏", "Favorite", "お気に入り"));
    const auto title = Text(game->display_title.empty() ? game->title : game->display_title);
    const auto subtitle = Text(game->subtitle);
    subtitle_->setVisible(!subtitle.isEmpty());
    subtitle_->setToolTip(Qt::convertFromPlainText(subtitle));
    const bool fullTitle = page || items_->Compact();
    subtitle_->setText(fullTitle ? subtitle
                                 : subtitle_->fontMetrics().elidedText(subtitle, Qt::ElideRight, 256));
    if (page)
    {
        const auto metadata = library_.GetMetadata(game->id);
        QStringList summary;
        summary << QString(Ui("累计时长  %1", "Play time  %1", "プレイ時間  %1"))
                       .arg(history::Duration(game->play_seconds));
        if (!game->last_played.empty())
        {
            summary << QString(Ui("最近游玩  %1", "Last played  %1", "最終プレイ  %1"))
                           .arg(history::Time(game->last_played));
        }
        if (const auto* info = std::get_if<Metadata>(&metadata))
        {
            for (const auto* key : {"developer", "released", "rating"})
            {
                if (const auto it = info->fields.find(key); it != info->fields.end())
                {
                    summary << Text(it->second.value).simplified();
                }
            }
            QStringList overview;
            for (auto* field : {"tags", "description"})
            {
                if (const auto it = info->fields.find(field); it != info->fields.end())
                {
                    overview << Text(it->second.value);
                }
            }
            description_->setText(overview.join("\n\n"));
            description_->setVisible(!overview.isEmpty());
        }
        pageSummary_->setText(summary.join("   ·   "));
        pageSummary_->setVisible(!summary.isEmpty());
        if (const auto* info = std::get_if<Metadata>(&metadata))
        {
            const auto related = info->fields.find("related");
            if (related != info->fields.end())
            {
                QStringList seen;
                for (const auto& value : Text(related->second.value).split('\n', Qt::SkipEmptyParts))
                {
                    const auto relatedTitle = value.trimmed();
                    if (relatedTitle.isEmpty() || seen.contains(relatedTitle))
                    {
                        continue;
                    }
                    seen << relatedTitle;
                    auto* search = new QPushButton(relatedTitle, relatedPanel_);
                    search->setObjectName("link");
                    search->setProperty("relatedSearch", true);
                    search->setToolTip(Ui("先查看本地匹配，可按需联网预览",
                                          "Check your library first, then preview online",
                                          "ライブラリを確認し、必要に応じてオンラインでプレビュー"));
                    search->setStyleSheet("text-align: left;");
                    relatedLayout_->addWidget(search);
                    connect(search, &QPushButton::clicked, this,
                            [this, relatedTitle, source = Text(related->second.source)]
                            {
                                ShowMetadata(relatedTitle, source, true);
                            });
                }
                relatedPanel_->setVisible(!seen.isEmpty());
            }
        }
    }
    title_->setToolTip(Qt::convertFromPlainText(title));
    title_->setText(fullTitle ? title : title_->fontMetrics().elidedText(title, Qt::ElideRight, 256));
    ShowPlayStatus();
    const auto date = QDateTime::fromString(Text(game->created_at), Qt::ISODateWithMs).toLocalTime();
    added_->setText(Ui("添加于  ", "Added  ", "追加日  ") + date.toString("yyyy-MM-dd"));
    QPixmap banner(art_->size() * devicePixelRatioF());
    banner.setDevicePixelRatio(devicePixelRatioF());
    banner.fill(Qt::transparent);
    QPainter painter(&banner);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto cover = Cover(directory_, Text(game->id));
    const Journal journal(library_.File());
    if (page)
    {
        hero->SetBackdrop(directory_, Text(game->id), settings_, cover);
        const auto personal = journal.Personal(game->id);
        if (const auto* record = std::get_if<Journal::Json>(&personal))
        {
            const auto rating = record->at("rating").get<int>();
            review_->setText(review_->text() + "   " +
                             (rating ? QString("%1 / 10").arg(rating) : Ui("未评分", "Unrated", "未評価")));
            QStringList lines;
            for (const auto& tag : record->at("tags"))
            {
                lines << "#" + Text(tag.get<std::string>());
            }
            if (record->at("note") != "")
            {
                lines << Text(record->at("note").get<std::string>()).simplified();
            }
            personal_->setText(personal_->fontMetrics().elidedText(lines.join("   "), Qt::ElideRight, 256));
            personal_->setVisible(!lines.isEmpty());
        }
    }
    PaintCover(painter, art_->rect(), cover, CoverOpacity(*game));
    painter.end();
    static_cast<DetailCover*>(art_)->SetImage(banner);

    {
        const QSignalBlocker block(programs_);
        programs_->clear();
        programs_->setPlaceholderText(Ui("请选择版本与安装实例", "Choose an edition or installation",
                                         "バージョンとインストール先を選択"));
        const auto previous = settings_.value("installation/" + Text(game->id)).toString();
        int programIndex = -1;
        for (const auto& edition : game->editions)
        {
            const auto editionId = Text(edition.id);
            if (edition.installations.empty())
            {
                programs_->addItem(Text(edition.name) +
                                   Ui("  ·  未安装", "  ·  Not installed", "  ·  未インストール"));
                programs_->setItemData(programs_->count() - 1, editionId, editionRole);
                if (previous == editionId)
                {
                    programIndex = programs_->count() - 1;
                }
            }
            for (const auto& installation : edition.installations)
            {
                const auto path = Text(installation.executable);
                const auto mode = installation.steam_app_id.empty()
                                      ? QString()
                                      : "Steam " + Text(installation.steam_app_id) + "  ·  ";
                programs_->addItem(mode + Text(edition.name) + "  ·  " + QFileInfo(path).fileName(),
                                   Text(installation.id));
                programs_->setItemData(programs_->count() - 1, path, Qt::ToolTipRole);
                programs_->setItemData(programs_->count() - 1, editionId, editionRole);
                if (previous == Text(installation.id))
                {
                    programIndex = programs_->count() - 1;
                }
            }
        }
        // 列表顺序和程序名都可能重复或改变，只按档案中的稳定 ID 恢复选择。
        if (programIndex < 0 && programs_->count() > 1)
        {
            int valid = -1;
            for (int i = 0; i < programs_->count(); ++i)
            {
                if (QFileInfo(programs_->itemData(i, Qt::ToolTipRole).toString()).isFile())
                {
                    if (valid >= 0)
                    {
                        valid = -1;
                        break;
                    }
                    valid = i;
                }
            }
            programIndex = valid;
        }
        programs_->setCurrentIndex(programs_->count() == 1 ? 0 : programIndex);
    }
    ShowProgram();
}

void LibraryWindow::RememberProgram(const std::string& game, const std::string& selection)
{
    settings_.setValue("installation/" + Text(game), Text(selection));
}

void LibraryWindow::ShowProgram()
{
    const auto path = programs_->currentData(Qt::ToolTipRole).toString();
    path_->setToolTip(Qt::convertFromPlainText(path));
    path_->setText(path_->fontMetrics().elidedText(path, Qt::ElideMiddle, 256));
    path_->setVisible(!path.isEmpty());
    // 版本选择器保留稳定 ID 和角色数据，界面只显示一组启动按钮。
    programs_->hide();
    launchOptions_->setIcon(Symbol(Glyph::Down));
    launchOptions_->setVisible(programs_->count() > 0);
    primary_->setToolTip(Qt::convertFromPlainText(programs_->currentText() + "\n" + path));
    missingProgram_ = !path.isEmpty() && !QFileInfo(path).isFile();
    const auto installation = programs_->currentData().toString().toStdString();
    for (auto* action : gameMenu_->findChildren<QAction*>())
    {
        if (action->objectName() == "save.list" || action->objectName() == "game.relocate" ||
            action->objectName() == "game.unlink" || action->objectName() == "game.uninstall" ||
            action->objectName() == "ui.gameFolder" || action->objectName() == "ui.saveFolder")
        {
            action->setEnabled(!installation.empty());
        }
    }
    if (const auto* game = Current())
    {
        QString ids = Ui("作品 ID", "Game ID", "作品 ID") + QString("  ") + Text(game->id);
        if (programs_->currentIndex() >= 0)
        {
            ids += QString("\n") + Ui("版本 ID", "Edition ID", "バージョン ID") + "  " +
                   programs_->currentData(editionRole).toString();
        }
        if (!installation.empty())
        {
            ids += QString("\n") + Ui("安装 ID", "Installation ID", "インストール ID") + "  " +
                   Text(installation);
        }
        identity_->setText(ids);
        identity_->setToolTip(ids);
    }
#ifdef Q_OS_WIN
    auto* arguments = gameMenu_->findChild<QAction*>("ui.launchArguments");
    arguments->setEnabled(false);
    launchPresets_->clear();
    launchPresets_->setEnabled(true);
    reviewPreset_->setEnabled(!installation.empty());
    if (!installation.empty())
    {
        const LaunchPresets presets(library_, installation);
        const auto result = presets.List();
        if (const auto* error = std::get_if<Error>(&result))
        {
            launchPresets_->addItem(ErrorText(*error));
            launchPresets_->setItemData(0, Text(error->code), Qt::ToolTipRole);
            launchPresets_->setEnabled(false);
            reviewPreset_->setEnabled(false);
        }
        else
        {
            const auto& info = std::get<LaunchPresets::Json>(result);
            arguments->setEnabled(info.at("steam_app_id") == "");
            const auto defaultPreset = info.at("default_preset").get<std::string>();
            const auto lastPreset = info.at("last_preset").get<std::string>();
            QString direct = Ui("直接启动", "Direct", "直接起動");
            if (defaultPreset == "direct")
            {
                direct += Ui(" · 默认", " · Default", " · 既定");
            }
            if (lastPreset == "direct")
            {
                direct += Ui(" · 最近", " · Recent", " · 最近");
            }
            launchPresets_->addItem(direct, "direct");
            for (const auto& preset : info.at("presets"))
            {
                const auto id = preset.at("id").get<std::string>();
                auto name = Text(preset.at("name").get<std::string>());
                if (id == defaultPreset)
                {
                    name += Ui(" · 默认", " · Default", " · 既定");
                }
                if (id == lastPreset)
                {
                    name += Ui(" · 最近", " · Recent", " · 最近");
                }
                launchPresets_->addItem(name, Text(id));
            }
            const auto selected = lastPreset.empty() ? defaultPreset : lastPreset;
            launchPresets_->setCurrentIndex(qMax(0, launchPresets_->findData(Text(selected))));
        }
    }
    // 只有直接启动时无需常驻方案选择器，审阅仍可从管理程序打开。
    const bool choose = !launchPresets_->isEnabled();
    launchPresets_->setVisible(choose);
    reviewPreset_->setVisible(choose);
    gameMenu_->findChild<QAction*>("ui.reviewLaunch")->setEnabled(reviewPreset_->isEnabled());
#endif
    UpdateLaunch();
    ResetDetailTabs();
}

void LibraryWindow::PreviewCover()
{
    const auto* game = Current();
    if (!game)
    {
        return;
    }
    if (std::holds_alternative<Error>(library_.Show(game->id, game->revision)))
    {
        Refresh();
        return;
    }
    QDialog preview(this);
    const auto title = Text(game->display_title.empty() ? game->title : game->display_title);
    preview.setWindowTitle(title);
    preview.setObjectName("coverPreview");
    auto* layout = new QVBoxLayout(&preview);
    auto* image = new QLabel;
    image->setPixmap(ScaledCover(directory_, *game, size() * 0.8));
    layout->addWidget(image);
    auto* name = Label(title);
    name->setToolTip(Qt::convertFromPlainText(title));
    name->setWordWrap(true);
    name->setMaximumWidth(qMax(300, image->pixmap().width()));
    name->setAlignment(Qt::AlignCenter);
    layout->addWidget(name, 0, Qt::AlignHCenter);
    preview.exec();
}

void LibraryWindow::PopulateLaunchMenu()
{
    launchMenu_->clear();
    if (!Current())
    {
        return;
    }
    const auto id = Current()->id;
    for (int i = 0; i < programs_->count(); ++i)
    {
        const auto installation = programs_->itemData(i);
        const auto edition = programs_->itemData(i, editionRole);
        auto* action = launchMenu_->addAction(programs_->itemText(i).replace("&", "&&"));
        action->setCheckable(true);
        action->setChecked(i == programs_->currentIndex());
        action->setToolTip(programs_->itemData(i, Qt::ToolTipRole).toString());
        connect(action, &QAction::triggered, this,
                [this, id, installation, edition, i]
                {
                    // 菜单打开时后台可能刷新，不能再按旧行号启动。
                    if (Current() && Current()->id == id && programs_->itemData(i) == installation &&
                        programs_->itemData(i, editionRole) == edition)
                    {
                        programs_->setCurrentIndex(i);
                        primary_->click();
                    }
                });
    }
    launchMenu_->addSeparator();
#ifdef Q_OS_WIN
    if (launchPresets_->count() > 1)
    {
        auto* presets = launchMenu_->addMenu(Ui("启动方案", "Launch preset", "起動設定"));
        for (int i = 0; i < launchPresets_->count(); ++i)
        {
            auto* action = presets->addAction(launchPresets_->itemText(i));
            action->setCheckable(true);
            action->setChecked(i == launchPresets_->currentIndex());
            connect(action, &QAction::triggered, this,
                    [this, i, id, key = launchPresets_->itemData(i)]
                    {
                        if (Current() && Current()->id == id && launchPresets_->itemData(i) == key)
                        {
                            launchPresets_->setCurrentIndex(i);
                        }
                    });
        }
    }
    launchMenu_->addAction(gameMenu_->findChild<QAction*>("ui.launchArguments"));
    launchMenu_->addAction(gameMenu_->findChild<QAction*>("ui.reviewLaunch"));
#endif
    launchMenu_->addAction(gameMenu_->findChild<QAction*>("game.install"));
    launchMenu_->addAction(gameMenu_->findChild<QAction*>("game.relocate"));
}
