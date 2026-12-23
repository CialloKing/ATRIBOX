#include "accounts.hpp"
#include "application/sessions.hpp"
#include "artwork.hpp"
#include "library_window.hpp"
#include "sync.hpp"
#include "theme.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QMenu>
#include <QMessageBox>
#include <QPixmapCache>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QTabWidget>
#include <QTimer>

#ifdef Q_OS_WIN
#include "login.hpp"
#endif

void LibraryWindow::Preferences()
{
    QDialog dialog(this);
    dialog.setWindowTitle(Ui("设置", "Settings", "設定"));
    QVBoxLayout layout(&dialog);
    layout.setContentsMargins(16, 16, 16, 16);
    QTabWidget tabs;
    tabs.setObjectName("settingsTabs");
    layout.addWidget(&tabs, 1);
    auto addPage = [&](QWidget* content, const QString& title)
    {
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setWidget(content);
        tabs.addTab(scroll, title);
    };
    auto* page = new QWidget;
    auto* form = new QFormLayout(page);
    form->setContentsMargins(8, 8, 16, 12);
    form->setSpacing(13);
    addPage(page, Ui("常规", "General", "一般"));
    addPage(ExternalAccounts(library_.File(),
                             [this]
                             {
                                 Refresh();
                             }),
            Ui("外部账号", "External accounts", "外部アカウント"));
    QComboBox language, metadataLanguage, theme, primary, secondary;
    language.addItems(QStringList() << "简体中文" << "English" << "日本語");
    language.setCurrentIndex(uiLanguage);
    metadataLanguage.setObjectName("metadataLanguage");
    metadataLanguage.addItem(Ui("来源默认", "Provider default", "取得元の既定値"), "");
    metadataLanguage.addItem("简体中文", "zh-Hans");
    metadataLanguage.addItem("English", "en");
    metadataLanguage.addItem("日本語", "ja");
    metadataLanguage.setCurrentIndex(qMax(0, metadataLanguage.findData(settings_.value("metadataLanguage"))));
    metadataLanguage.setToolTip(
        Ui("用于后续资料查询。来源不支持时保留可用资料。",
           "Applies to future lookups. Providers may return another language.",
           "次回の検索から適用します。対応していない場合は取得できる情報を使います。"));
    theme.addItems(QStringList() << Ui("浅色", "Light", "ライト") << Ui("深色", "Dark", "ダーク")
                                 << Ui("跟随系统", "System", "システム")
                                 << Ui("自定义", "Custom", "カスタム"));
    const int mode = settings_.value("theme", 0).toInt();
    theme.setCurrentIndex(mode >= 0 && mode < theme.count() ? mode : 0);
    auto custom = CustomTheme::Decode(settings_.value("customTheme").toByteArray()).value_or(CustomTheme());
    primary.addItem(Ui("登记标题", "Library title", "登録タイトル"), "");
    secondary.addItem(Ui("不显示", "Off", "表示しない"), "");
    secondary.addItem(Ui("登记标题", "Library title", "登録タイトル"), "title");
    auto titles = [&](QComboBox& box, const char* key)
    {
        box.addItem(Ui("原文", "Original", "原題"), "original");
        box.addItem("简体中文", "name_cn");
        box.addItem("English", "english");
        box.setCurrentIndex(qMax(0, box.findData(settings_.value(key, ""))));
        box.setObjectName(key);
    };
    titles(primary, "primary");
    titles(secondary, "secondary");
    language.setObjectName("language");
    theme.setObjectName("theme");
    form->addRow(Ui("界面语言 / Language", "Interface language", "表示言語 / Language"), &language);
    form->addRow(Ui("主标题", "Title", "メインタイトル"), &primary);
    form->addRow(Ui("副标题", "Subtitle", "サブタイトル"), &secondary);
    form->addRow(Ui("资料语言", "Metadata language", "作品情報の言語"), &metadataLanguage);
    QHBoxLayout themes;
    themes.addWidget(&theme, 1);
    QPushButton customize(Ui("调色…", "Colors…", "配色…"));
    customize.setObjectName("themeEditor");
    themes.addWidget(&customize);
    form->addRow(Ui("主题", "Theme", "テーマ"), &themes);
    connect(&customize, &QPushButton::clicked, &dialog,
            [&]
            {
                QImage cover;
                // 使用作品的实际取景。占位画和已被其他入口隐藏的作品不参与取色。
                if (const auto* game = Current();
                    game && std::holds_alternative<atri::Game>(library_.Show(game->id)))
                {
                    const auto id = QString::fromStdString(game->id);
                    cover = CropCover(ReadCover(CoverPath(directory_, id)),
                                      settings_.value("crop/" + id).toMap());
                }
                if (EditTheme(dialog, custom, cover))
                {
                    theme.setCurrentIndex(3);
                }
            });
    auto option = [&](const char* key, const char* label, bool initial = false)
    {
        auto* check = new QCheckBox(label);
        check->setObjectName(key);
        check->setChecked(settings_.value(key, initial).toBool());
        form->addRow(check);
        return check;
    };
    auto* effects = option("animation", Ui("图片过渡", "Image transitions", "画像の切り替え効果"), true);
    auto* performance =
        option("performance", Ui("性能模式 · 停用动效并缩减缓存", "Performance mode · less cache, no effects",
                                 "省負荷モード・キャッシュ削減と効果の無効化"));
    effects->setDisabled(performance->isChecked());
    connect(performance, &QCheckBox::toggled, effects, &QCheckBox::setDisabled);
#ifdef Q_OS_WIN
    option("autoSaveMonitor",
           Ui("未设置存档位置时，启动游戏自动申请管理员权限监控存档",
              "Ask for admin access to find saves on launch when no rules are set",
              "保存先が未設定なら、ゲーム起動時に管理者権限を求めてセーブを監視"),
           true)
        ->setToolTip(
            Ui("仅为 atribox-monitor.exe 申请权限。拒绝授权仍会启动游戏。关闭此项会停止自动监控。",
               "Only atribox-monitor.exe requests elevation. Declining still starts the game. Turning this "
               "off stops automatic monitoring.",
               "管理者権限は atribox-monitor.exe "
               "のみが要求します。拒否してもゲームは起動します。無効にすると自動監視は終了します。"));
    option("capture", Ui("Ctrl+Alt+F9 截取前台游戏窗口", "Ctrl+Alt+F9 captures the foreground game",
                         "Ctrl+Alt+F9 で手前のゲームを撮影"));
    option("spoiler",
           Ui("新截图默认标记为剧透", "Mark new screenshots as spoilers", "新しい画像をネタバレにする"));
    const auto shortcut = LoginShortcut::ForProfile(directory_);
    const auto state = shortcut.State();
    QCheckBox login(Ui("登录 Windows 时启动", "Start when I sign in to Windows", "Windows ログオン時に起動"));
    login.setObjectName("login");
    login.setChecked(state == LoginState::On || state == LoginState::AllUsers);
    login.setEnabled(state == LoginState::Off || state == LoginState::On);
    if (state == LoginState::AllUsers)
    {
        login.setText(Ui("登录启动由整机安装管理", "Sign-in launch is managed for all users",
                         "ログオン時の起動は全ユーザー共通の設定です"));
    }
    else if (state == LoginState::Unavailable)
    {
        login.setText(Ui("登录启动不可用，请检查已有快捷方式",
                         "Sign-in launch unavailable. Check existing shortcut.",
                         "ログオン設定を利用できません。ショートカットを確認してください"));
    }
    form->addRow(&login);
#endif
    option("startInTray", Ui("启动时进入托盘", "Start in tray", "トレイで起動"));
    option("tray", Ui("关闭窗口时保留在托盘", "Close to tray", "閉じるとトレイに格納"));
#ifdef Q_OS_WIN
    option("hideOnLaunch", Ui("启动游戏时隐藏，结束后恢复", "Hide during play and restore on exit",
                              "プレイ中に隠し、終了後に再表示"));
#endif
    auto* privacy = new QPushButton(Ui("解锁隐私作品…", "Unlock hidden games…", "非表示の作品を開く…"));
    privacy->setObjectName("unlock");
    form->addRow(privacy);
    auto* imports =
        new QPushButton(Ui("从同步目标导入作品…", "Import from sync target…", "同期先から作品を追加…"));
    form->addRow(imports);
    connect(imports, &QPushButton::clicked, &dialog,
            [&]
            {
                ManageSync(dialog, library_.File(), "", "");
                Refresh();
            });
    auto* devices = new QPushButton(Ui("便携档案与设备…", "Profile devices…", "プロファイルと端末…"));
    devices->setObjectName("manageDevices");
    form->addRow(devices);
    connect(devices, &QPushButton::clicked, &dialog,
            [&]
            {
                if (ChooseDevice(&dialog, library_.File()))
                {
                    Refresh();
                }
            });
    auto* backups =
        new QPushButton(Ui("数据库备份与恢复…", "Database backups…", "データベースのバックアップ…"));
    form->addRow(backups);
    connect(backups, &QPushButton::clicked, &dialog,
            [&]
            {
                ManageBackups(&dialog, library_.File());
            });
    connect(privacy, &QPushButton::clicked, &dialog,
            [&]
            {
                dialog.done(2);
            });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Save)->setText(Ui("保存", "Save", "保存"));
    buttons->button(QDialogButtonBox::Cancel)->setText(Ui("取消", "Cancel", "キャンセル"));
    // 高缩放时只滚动选项，保留底部保存和取消按钮。
    layout.addWidget(buttons);
    page->ensurePolished();
    const auto preferred = page->sizeHint() + QSize(48, 136);
    dialog.resize(preferred.expandedTo(QSize(600, 600))
                      .boundedTo(screen()->availableGeometry().size() - QSize(48, 88)));
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    const auto action = dialog.exec();
    if (action == 2)
    {
        Unlock();
    }
    else if (action == QDialog::Accepted)
    {
        settings_.setValue("language", language.currentIndex());
        settings_.setValue("metadataLanguage", metadataLanguage.currentData());
        settings_.setValue("theme", theme.currentIndex());
        settings_.setValue("customTheme", custom.Encode());
        settings_.setValue("primary", primary.currentData());
        settings_.setValue("secondary", secondary.currentData());
        for (auto* check : page->findChildren<QCheckBox*>())
        {
#ifdef Q_OS_WIN
            // 登录启动以系统快捷方式为准，不把另一台电脑的状态保存在便携档案中。
            if (check == &login)
            {
                continue;
            }
#endif
            settings_.setValue(check->objectName(), check->isChecked());
        }
        settings_.sync();
        if (settings_.status() != QSettings::NoError)
        {
            QMessageBox::warning(this, brandName,
                                 Ui("设置保存失败", "Could not save settings", "設定を保存できません"));
        }
#ifdef Q_OS_WIN
        else if (login.isEnabled() && login.isChecked() != (state == LoginState::On) &&
                 !shortcut.SetEnabled(login.isChecked()))
        {
            QMessageBox::warning(
                this, brandName,
                Ui("登录启动设置失败，请检查启动文件夹与已有快捷方式。",
                   "Could not update sign-in launch. Check the Startup folder and shortcut.",
                   "ログオン設定を更新できません。スタートアップフォルダーを確認してください。"));
        }
        if (!settings_.value("autoSaveMonitor", true).toBool())
        {
            saveWatches_.clear();
        }
#endif
        Rebuild();
    }
}

void LibraryWindow::UpdateTray()
{
    tray_.hide();
    auto* old = tray_.contextMenu();
    tray_.setContextMenu(nullptr);
    delete old;
    disconnect(&tray_, nullptr, this, nullptr);
    if (!settings_.value("tray").toBool() && !settings_.value("startInTray").toBool() &&
        !settings_.value("hideOnLaunch").toBool())
    {
        return;
    }
    auto restore = [this]
    {
        Refresh();
        showNormal();
        raise();
        activateWindow();
    };
    auto* menu = new QMenu(this);
    menu->addAction(Ui("打开 ATRIBOX", "Open ATRIBOX", "ATRIBOX を開く"), this, restore);
#ifdef Q_OS_WIN
    // 托盘不缓存标题和封面。只在展开时绑定可见作品，点击时由首页入口重新核对。
    auto* resume = menu->addAction(Ui("继续最近游玩的作品", "Resume last game", "前回のゲームを再開"));
    resume->setObjectName("trayResume");
    resume->setEnabled(false);
    connect(menu, &QMenu::aboutToShow, this,
            [this, resume]
            {
                resume->setData(QVariant());
                resume->setEnabled(false);
                if (QApplication::activeModalWidget())
                {
                    return;
                }
                const auto result = library_.List("", "", "", "", atri::LibraryView("-last_played"));
                const auto* games = std::get_if<atri::Games>(&result);
                if (games && !games->empty() && !games->front().last_played.empty())
                {
                    resume->setData(QString::fromStdString(games->front().id));
                    resume->setEnabled(true);
                }
            });
    connect(resume, &QAction::triggered, this,
            [this, resume]
            {
                const auto id = resume->data().toString().toStdString();
                if (!id.empty() && !QApplication::activeModalWidget())
                {
                    showNormal();
                    raise();
                    activateWindow();
                    ResumeGame(id);
                }
            });
#endif
    menu->addAction(Ui("退出", "Quit", "終了"), this,
                    [this]
                    {
                        // 显式退出时不要让 closeEvent 再次将窗口隐藏到托盘。
                        tray_.hide();
                        qApp->quit();
                    });
    tray_.setIcon(BrandIcon());
    tray_.setToolTip(brandName);
    tray_.setContextMenu(menu);
    connect(&tray_, &QSystemTrayIcon::activated, this,
            [restore](QSystemTrayIcon::ActivationReason reason)
            {
                if (reason == QSystemTrayIcon::Trigger)
                {
                    restore();
                }
            });
    if (QSystemTrayIcon::isSystemTrayAvailable())
    {
        tray_.show();
    }
}

void LibraryWindow::closeEvent(QCloseEvent* event)
{
    if (tray_.isVisible() && QSystemTrayIcon::isSystemTrayAvailable() && settings_.value("tray").toBool())
    {
        hide();
        QPixmapCache::clear();
        event->ignore();
        return;
    }
    QWidget::closeEvent(event);
}

#ifdef Q_OS_WIN
void LibraryWindow::AfterLaunch(const std::string& game)
{
    if (!tray_.isVisible() || !QSystemTrayIcon::isSystemTrayAvailable() ||
        !settings_.value("hideOnLaunch").toBool())
    {
        return;
    }
    hide();
    QPixmapCache::clear();
    auto* poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this,
            [this, poll, game, seen = false, remaining = 30]() mutable
            {
                const auto sessions = atri::Playtime(library_.File()).List(game);
                bool active = false;
                if (auto* rows = std::get_if<atri::Sessions>(&sessions))
                {
                    for (const auto& row : *rows)
                    {
                        active |= row.state == "running";
                    }
                }
                seen |= active;
                if (isVisible() || (!active && (seen || --remaining <= 0)))
                {
                    poll->stop();
                    poll->deleteLater();
                    if (!isVisible())
                    {
                        Refresh();
                        showNormal();
                    }
                }
            });
    poll->start(1000);
}
#endif
