#include "application/privacy.hpp"
#include "application/sessions.hpp"
#include "application/sync.hpp"
#include <QtGlobal>
#ifdef Q_OS_WIN
#include "application/presets.hpp"
#include "login.hpp"
#endif
#include "artwork.hpp"
#include "batch_metadata.hpp"
#include "game_list.hpp"
#include "import.hpp"
#include "library_window.hpp"
#include "link_review.hpp"
#include "metadata.hpp"
#include "save_rules.hpp"
#include "subject.hpp"
#include "sync.hpp"
#include "theme.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QBuffer>
#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDeadlineTimer>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSemaphore>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTimer>
#include <QTreeWidget>
#include <QUrlQuery>
#include <QVariantAnimation>
#include <QWheelEvent>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

namespace
{
bool CheckCoverGrid(const QString& directory)
{
    QSettings settings(directory + "/grid.ini", QSettings::IniFormat);
    GameList list(directory, settings);
    ApplyTheme(settings);
    list.SetLayout("covers");
    list.resize(826, 540);
    list.SetGames(atri::Games(4), "");
    list.show();
    // 多走几轮事件循环，避免只检查到滚动条显隐交替时恰好排满的一帧。
    for (int i = 0; i < 4; ++i)
    {
        QApplication::processEvents();
        if (list.visualItemRect(list.item(3)).top() != list.visualItemRect(list.item(0)).top() ||
            list.verticalScrollBar()->maximum() != 0)
        {
            return false;
        }
    }
    return true;
}

bool CheckAccounts(QWidget& dialog)
{
    auto* tabs = dialog.findChild<QTabWidget*>("settingsTabs");
    if (!tabs || tabs->tabText(1) != Ui("外部账号", "External accounts", "外部アカウント"))
    {
        return false;
    }
    auto* search = dialog.findChild<QLineEdit*>("settingsSearch");
    auto* about = dialog.findChild<QPushButton*>("settingsAbout");
    if (!about || !about->isVisible())
    {
        return false;
    }
    about->click();
    if (tabs->tabText(tabs->currentIndex()) != about->text())
    {
        return false;
    }
    search->setText(Ui("存储管理", "Storage", "ストレージ管理"));
    auto* usage = tabs->findChild<QTableWidget*>("storageUsage");
    if (!usage || !usage->isVisible() || about->isVisible())
    {
        return false;
    }
    search->setText("GitHub");
    if (tabs->currentIndex() != 1 || !dialog.findChild<QPushButton*>("manageTargets")->isVisible() ||
        tabs->findChild<QFrame*>("bangumi")->isVisible())
    {
        return false;
    }
    search->setText("no-setting-here");
    if (tabs->isVisible())
    {
        return false;
    }
    search->setText(Ui("主题", "Theme", "テーマ"));
    if (!dialog.findChild<QComboBox*>("theme")->isVisible() ||
        dialog.findChild<QComboBox*>("primary")->isVisible())
    {
        return false;
    }
    search->clear();
    tabs->setCurrentIndex(1);
    for (const auto* site : {"touchgal", "bangumi", "vndb"})
    {
        auto* panel = tabs->findChild<QFrame*>(site);
        if (!panel || !panel->isVisible() || !panel->findChild<QPushButton*>("verifyToken"))
        {
            return false;
        }
        bool masked = false;
        // 只查看输入框并取消，测试不能替换当前用户的系统凭据。
        QTimer::singleShot(0, panel,
                           [&]
                           {
                               auto* editor = QApplication::activeModalWidget();
                               auto* input = editor->findChild<QLineEdit*>("accessToken");
                               masked = input && input->text().isEmpty() &&
                                        input->echoMode() == QLineEdit::Password;
                               editor->close();
                           });
        panel->findChild<QPushButton*>("editToken")->click();
        if (!masked)
        {
            return false;
        }
    }
    for (const auto* site : {"nextmoe", "hikarinagi"})
    {
        auto* panel = tabs->findChild<QFrame*>(site);
        if (!panel || !panel->isVisible() || !panel->findChild<QPushButton*>("signIn") ||
            !panel->findChild<QPushButton*>("checkAccount") || !panel->findChild<QPushButton*>("signOut"))
        {
            return false;
        }
        // 截获浏览器请求，测试不打开外部页面，也不接受真实账号授权。
        QTextBrowser browser;
        QUrl opened;
        QObject::connect(&browser, &QTextBrowser::anchorClicked, &browser,
                         [&](const QUrl& url)
                         {
                             opened = url;
                         });
        QDesktopServices::setUrlHandler("https", &browser, "anchorClicked");
        QTimer::singleShot(0, panel,
                           []
                           {
                               // 等登录窗口的自动授权事件执行后再取消。
                               QTimer::singleShot(0, QApplication::activeModalWidget(), &QWidget::close);
                           });
        panel->findChild<QPushButton*>("signIn")->click();
        QDesktopServices::unsetUrlHandler("https");
        const bool next = QString(site) == "nextmoe";
        const QUrlQuery query(opened);
        const QUrl callback(query.queryItemValue("redirect_uri", QUrl::FullyDecoded));
        if (opened.scheme() != "https" ||
            opened.host() != (next ? "account.nextmoe.com" : "id.hikarinagi.org") ||
            query.queryItemValue("client_id") !=
                (next ? ATRIBOX_NEXTMOE_CLIENT_ID : ATRIBOX_HIKARINAGI_CLIENT_ID) ||
            query.queryItemValue("scope", QUrl::FullyDecoded) !=
                (next ? "openid profile catalog:read" : "openid user:read catalog:read offline_access") ||
            callback.scheme() != "http" || callback.host() != "127.0.0.1" ||
            callback.path() != QString("/callback/") + site ||
            (next ? callback.port() <= 0 : callback.port() != 23481))
        {
            return false;
        }
    }
    auto* window = dialog.window();
    tabs->findChild<QPushButton*>("manageTargets")->click();
    auto* center = window->findChild<QWidget*>("syncCenter");
    if (!center || !center->isVisible() || QApplication::activeModalWidget())
    {
        return false;
    }
    window->findChild<QPushButton*>("navigateBack")->click();
    return dialog.isVisible() && tabs->currentIndex() == 1 &&
           tabs->findChild<QPushButton*>("bangumiCollection");
}

bool InTrayOrMinimized(const LibraryWindow& window)
{
    return QSystemTrayIcon::isSystemTrayAvailable() ? !window.isVisible() : window.isMinimized();
}

bool CheckCloseAction(const QString& directory)
{
    const auto profile = directory + "/close";
    QSettings settings(profile + "/desktop.ini", QSettings::IniFormat);
    settings.setValue("tray", false);
    LibraryWindow window(FilePath(profile));
    window.show();
    const auto choose = [&](QMessageBox::ButtonRole role, bool remember)
    {
        QTimer::singleShot(0, &window,
                           [role, remember]
                           {
                               auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                               prompt->checkBox()->setChecked(remember);
                               for (auto* button : prompt->buttons())
                               {
                                   if (prompt->buttonRole(button) == role)
                                   {
                                       button->click();
                                       return;
                                   }
                               }
                               prompt->reject();
                           });
        return window.close();
    };
    if (choose(QMessageBox::RejectRole, true) || !window.isVisible() || window.isMinimized() ||
        choose(QMessageBox::AcceptRole, false) || !InTrayOrMinimized(window) ||
        settings.contains("closeAction"))
    {
        return false;
    }
    window.showNormal();
    if (choose(QMessageBox::AcceptRole, true) || !InTrayOrMinimized(window) ||
        settings.value("closeAction") != "tray")
    {
        return false;
    }
    settings.setValue("closeAction", "ask");
    window.showNormal();
    if (!choose(QMessageBox::DestructiveRole, true) || settings.value("closeAction") != "quit")
    {
        return false;
    }
    LibraryWindow reopened(FilePath(profile));
    reopened.show();
    return reopened.close();
}

bool DragColumn(QWidget& owner, const QString& name, int delta);

bool CheckLanguage(const QString& directory)
{
    const auto profile = directory + "/language";
    // 原先记住的任务栏最小化在设置中也应显示为托盘选项。
    QSettings(profile + "/desktop.ini", QSettings::IniFormat).setValue("closeAction", "minimize");
    LibraryWindow window(FilePath(profile));
    window.show();
    int categoryWidth = 0;
    for (int step = 0; step < 2; ++step)
    {
        window.findChild<QAction*>("ui.settings")->trigger();
        QApplication::processEvents();
        auto* dialog = window.findChild<QWidget*>("settingsPage");
        if (!dialog || !dialog->isVisible() || QApplication::activeModalWidget())
        {
            return false;
        }
        // 保存语言后重建设置页，分类和主导航的宽度应各自恢复。
        auto* categories = dialog->findChild<QWidget*>("settingsCategories");
        if (step == 0)
        {
            if (!DragColumn(window, "navigationPanes", 40) || !DragColumn(*dialog, "settingsPanes", 36))
            {
                return false;
            }
            categoryWidth = categories->width();
        }
        else if (categories->width() != categoryWidth)
        {
            return false;
        }
        auto* language = dialog->findChild<QComboBox*>("language");
        auto* choice = dialog->findChild<QComboBox*>("closeAction");
        auto* buttons = dialog->findChild<QDialogButtonBox*>();
        auto* save = buttons->button(QDialogButtonBox::Save);
        auto* cancel = buttons->button(QDialogButtonBox::Cancel);
        bool translated = language->currentText() == (step == 0 ? "简体中文" : "English") &&
                          choice->currentData() == "tray" && choice->count() == 3 &&
                          save->property("role") == "primary" && !cancel->property("role").isValid() &&
                          save->text() == (step == 0 ? "保存" : "Save") &&
                          cancel->text() == (step == 0 ? "取消" : "Cancel") && CheckAccounts(*dialog);
#ifdef Q_OS_WIN
        const auto* startup = dialog->findChild<QCheckBox*>("login");
        const auto* persistent = dialog->findChild<QCheckBox*>("persistentMonitor");
        auto* tray = dialog->findChild<QCheckBox*>("startInTray");
        if (!startup || !persistent || !tray || tray->isChecked() != (step == 1))
        {
            return false;
        }
        const bool initial = startup->isChecked();
        tray->toggle();
        if (startup->isChecked() != initial || persistent->isChecked())
        {
            return false;
        }
        auto* monitor = dialog->findChild<QCheckBox*>("autoSaveMonitor");
        translated = translated && monitor && monitor->isChecked() == (step == 0);
        if (monitor)
        {
            monitor->toggle();
        }
#endif
        auto* effects = dialog->findChild<QCheckBox*>("animation");
        auto* toggle = window.findChild<QPushButton*>("toggleNavigation");
        auto* sidebar = window.findChild<QWidget*>("sidebar");
        if (!effects || effects->isChecked() != (step == 0) ||
            (step == 1 && toggle->width() != toggle->height()))
        {
            return false;
        }
        effects->toggle();
        toggle->click();
        const auto* slide = sidebar->findChild<QVariantAnimation*>("uiMotion", Qt::FindDirectChildrenOnly);
        if (step == 0 ? !slide || slide->duration() != 200 : slide || sidebar->width() != 184 + 40)
        {
            return false;
        }
        language->setCurrentText(step == 0 ? "English" : "简体中文");
        choice->setCurrentIndex(choice->findData(step == 0 ? "tray" : "quit"));
        (step == 0 ? save : cancel)->click();
        // 保存会重建主窗口，等旧操作销毁后检查新界面。
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        if (!translated || window.findChild<QAction*>("ui.settings")->text() != "Settings" ||
            QSettings(profile + "/desktop.ini", QSettings::IniFormat).value("language").toInt() != 1)
        {
            return false;
        }
    }
    return !window.close() && InTrayOrMinimized(window);
}

#ifdef Q_OS_WIN
bool CheckElevationCancel(const QString& directory, const QString& cli)
{
    // 只禁止临时副本的执行权限，保留读取权限以完成方案审阅。测试不触发系统 UAC。
    const auto program = directory + "/权限测试.exe";
    if (!QFile::copy(cli, program) ||
        QProcess::execute(qEnvironmentVariable("SystemRoot") + "/System32/icacls.exe",
                          {QDir::toNativeSeparators(program), "/deny", "*S-1-1-0:(X)"}) != 0)
    {
        return false;
    }
    const auto profile = directory + "/elevation";
    const atri::Library library(FilePath(profile + "/atri.db"));
    const auto game = std::get<atri::Game>(library.Add("权限测试", "原版", FilePath(program)));
    QSettings(profile + "/desktop.ini", QSettings::IniFormat).setValue("autoSaveMonitor", false);
    LibraryWindow window(FilePath(profile));
    window.show();
    auto* launch = window.findChild<QAction*>("game.launch");
    int dialogs = 0;
    bool checked = false;
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, &window,
                     [&]
                     {
                         if (auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))
                         {
                             ++dialogs;
                             checked = prompt->objectName() == "gameElevationPrompt" &&
                                       prompt->defaultButton() == prompt->button(QMessageBox::Cancel) &&
                                       QDir::fromNativeSeparators(prompt->informativeText()) == program;
                             prompt->reject();
                         }
                     });
    watch.start(10);
    launch->trigger();
    QDeadlineTimer limit(4000);
    while (!launch->isEnabled() && !limit.hasExpired())
    {
        QApplication::processEvents(QEventLoop::WaitForMoreEvents, 20);
    }
    return checked && dialogs == 1 && launch->isEnabled() &&
           std::get<atri::Game>(library.Show(game.id)).status == "unplayed";
}

bool CheckFirstBackup(const QString& directory, const QString& cli)
{
    using Json = atri::Saves::Json;
    const auto game = directory + "/FirstBackup";
    const auto program = game + "/Game.exe";
    if (!QDir().mkpath(game + "/SaveData") || !QFile::copy(cli, program))
    {
        return false;
    }
    const atri::Library library(FilePath(directory + "/backup-profile/atri.db"));
    const auto added = std::get<atri::Game>(library.Add("测试备份", "原版", FilePath(program)));
    const auto id = added.editions.front().installations.front().id;
    auto revision = added.revision;
    const atri::Saves saves(library.File());
    // 用前后采样生成同结构的监控结果，整目录还应收录本次未变动的槽位。
    QFile slot(game + "/SaveData/old.sav");
    if (!slot.open(QIODevice::WriteOnly) || slot.write("save") != 4)
    {
        return false;
    }
    slot.close();
    const auto before = std::get<Json>(saves.Observe(id));
    if (!slot.copy(game + "/SaveData/new.sav"))
    {
        return false;
    }
    auto report = std::get<Json>(saves.Observe(id, before.at("observation")));
    report["incomplete"] = false;
    QWidget parent;
    // 没有候选时也能手选目录。进入高级设置只交接选择，不应写入规则。
    auto empty = report;
    empty["directories"].clear();
    empty["candidates"].clear();
    const auto native = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QTimer::singleShot(0, &parent,
                       [&]
                       {
                           auto* dialog = QApplication::activeModalWidget();
                           QTimer::singleShot(0, dialog,
                                              [&]
                                              {
                                                  auto* picker = qobject_cast<QFileDialog*>(
                                                      QApplication::activeModalWidget());
                                                  picker->setDirectory(game + "/SaveData");
                                                  static_cast<QDialog*>(picker)->accept();
                                              });
                           dialog->findChild<QPushButton*>("monitorBrowse")->click();
                           dialog->findChild<QPushButton*>("monitorAdvanced")->click();
                           dialog->close();
                       });
    const auto draft = MonitorSaveFiles(parent, saves, id, revision, {}, nullptr, empty, program);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, native);
    if (draft.saved || draft.roots.size() != 1 || draft.roots.front().at("path") != "SaveData" ||
        !std::get<Json>(saves.Rules(id)).at("rules").is_null())
    {
        return false;
    }
    QTimer check;
    QObject::connect(
        &check, &QTimer::timeout,
        [&]
        {
            auto* dialog = QApplication::activeModalWidget();
            auto* tree = dialog->findChild<QTreeWidget*>("monitorLocations");
            auto* action = dialog->findChild<QPushButton*>("primary");
            auto* row = tree->topLevelItem(0);
            if (row->checkState(0) == Qt::Unchecked && !action->isEnabled())
            {
                row->setCheckState(0, Qt::Checked);
            }
            else if (action->isEnabled() &&
                     dialog->findChild<QPlainTextEdit*>("monitorPreview")->toPlainText().contains("old.sav"))
            {
                action->click();
            }
        });
    QTimer::singleShot(3000, &check,
                       []
                       {
                           if (auto* dialog = QApplication::activeModalWidget())
                           {
                               dialog->close();
                           }
                       });
    check.start(20);
    const auto result = MonitorSaveFiles(parent, saves, id, revision, {}, nullptr, report, program);
    check.stop();
    if (!result.saved || !std::get<Json>(saves.Rules(id)).at("rules").at("auto_exit").get<bool>())
    {
        return false;
    }
    QDeadlineTimer limit(3000);
    while (!limit.hasExpired())
    {
        QApplication::processEvents(QEventLoop::WaitForMoreEvents, 20);
        const auto snapshots = std::get<Json>(saves.List(id));
        if (!snapshots.empty())
        {
            return snapshots.size() == 1 && snapshots.front().at("count") == 2;
        }
    }
    return false;
}

bool CheckSaveMonitor(QWidget& rules, const QString& directory, const QString& program, bool replace)
{
    auto* monitor = rules.findChild<QPushButton*>("monitorSaves");
    if (!monitor || !monitor->isVisible() || !monitor->isEnabled() ||
        (replace &&
         monitor->text() != Ui("重新监控游戏进程", "Monitor game again", "ゲームプロセスを再監視")))
    {
        return false;
    }
    const auto folder = directory + "/Save_Data";
    const auto slot = folder + "/save01.dat";
    const auto nested = folder + "/slot03";
    if (!QDir().mkpath(nested))
    {
        return false;
    }
    // 临时程序等待标准输入，测试进程模拟同一时段内来源未知的目录变化。
    QProcess child;
    child.start(program, {"--data-dir", directory + "/fixture", "mcp", "serve"});
    if (!child.waitForStarted(3000))
    {
        return false;
    }
    QTimer tick;
    bool reviewed = false;
    bool requested = false, watching = false;
    QObject::connect(
        &tick, &QTimer::timeout, &rules,
        [&]
        {
            auto* dialog = QApplication::activeModalWidget();
            auto* mode = dialog->findChild<QComboBox*>("monitorMode");
            auto* action = dialog->findChild<QPushButton*>("primary");
            auto* tree = dialog->findChild<QTreeWidget*>("monitorLocations");
            // 测试程序没有提权入口。失败后只应展示目录清单，不能自行开始监听。
            if (!requested)
            {
                requested = true;
                action->click();
            }
            else if (!watching && mode->currentIndex() == 1 && mode->isEnabled())
            {
                watching = true;
                auto* list = dialog->findChild<QListWidget*>("monitorFolders");
                for (int i = 0; i < list->count(); ++i)
                {
                    auto* item = list->item(i);
                    item->setCheckState(QFileInfo(item->text()) == QFileInfo(directory) ? Qt::Checked
                                                                                        : Qt::Unchecked);
                }
                action->click();
            }
            else if (action->isEnabled() &&
                     action->text() == Ui("停止并查看", "Stop and review", "停止して確認"))
            {
                for (const auto& path : {slot, folder + "/save02.dat", nested + "/save03.dat"})
                {
                    QFile file(path);
                    if (file.open(QIODevice::WriteOnly))
                    {
                        file.write("save");
                    }
                }
                action->click();
            }
            else if (mode->isEnabled())
            {
                dialog->close();
            }
            else if (tree->isVisible())
            {
                auto* path = dialog->findChild<QLineEdit*>();
                auto* group = tree->topLevelItem(0);
                const auto find = [&](const QString& name)
                {
                    return tree->findItems(name, Qt::MatchExactly | Qt::MatchRecursive).value(0);
                };
                auto* file = find("save01.dat");
                auto* subfolder = find("slot03");
                auto* third = find("save03.dat");
                if (tree->topLevelItemCount() != 1 || !group->isExpanded() || group->childCount() != 3 ||
                    !file || !subfolder || !third || third->parent() != subfolder || action->isEnabled() ||
                    QFileInfo(path->text()) != QFileInfo(folder))
                {
                    dialog->close();
                    return;
                }
                // 收起时勾选目录也要覆盖不可见的文件。
                group->setExpanded(false);
                group->setCheckState(0, Qt::Checked);
                reviewed = tree->itemsExpandable() && tree->expandsOnDoubleClick() && !group->isExpanded();
                group->setExpanded(true);
                tree->setCurrentItem(file);
                const auto high = Ui("置信度高", "High confidence", "信頼度 高");
                reviewed = reviewed && group->text(1).contains(high) && file->text(1).contains(high) &&
                           group->text(1).contains(Ui("写入进程未知", "Writer unknown", "書き込み元不明")) &&
                           file->checkState(0) == Qt::Checked && third->checkState(0) == Qt::Checked &&
                           QFileInfo(path->text()) == QFileInfo(slot);
                // 选中行的文字颜色不能让全选和半选都画成同一个实心方块。
                tree->setCurrentItem(group);
                const auto folderRow = tree->visualItemRect(group);
                const auto checked = tree->viewport()->grab(folderRow).toImage();
                file->setCheckState(0, Qt::Unchecked);
                reviewed = reviewed && group->isSelected() && group->checkState(0) == Qt::PartiallyChecked &&
                           action->isEnabled() && checked != tree->viewport()->grab(folderRow).toImage();
                file->setCheckState(0, Qt::Checked);
                reviewed = reviewed && group->checkState(0) == Qt::PartiallyChecked;
                group->setCheckState(0, Qt::Unchecked);
                reviewed = reviewed && third->checkState(0) == Qt::Unchecked && !action->isEnabled();
                (replace ? group : subfolder)->setCheckState(0, Qt::Checked);
                auto* change = dialog->findChild<QCheckBox*>("replaceSaveLocation");
                reviewed = reviewed && third->checkState(0) == Qt::Checked && change && change->isVisible() &&
                           !change->isChecked() && action->isEnabled() == !replace;
                if (reviewed && replace)
                {
                    change->click();
                }
                if (!action->isEnabled())
                {
                    dialog->close();
                    return;
                }
                action->click();
            }
        });
    tick.start(40);
    monitor->click();
    tick.stop();
    child.closeWriteChannel();
    auto* roots = rules.findChild<QListWidget*>("saveRoots");
    return child.waitForFinished(3000) && reviewed && roots->count() == 2 &&
           roots->item(1)->text().endsWith(replace ? "Save_Data" : "slot03/save03.dat");
}
#endif

bool DropFiles(QWidget& target, const QList<QUrl>& urls)
{
    QMimeData mime;
    mime.setUrls(urls);
    QDragEnterEvent enter(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&target, &enter);
    if (!enter.isAccepted())
    {
        return false;
    }
    QDropEvent drop(QPointF(5, 5), Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&target, &drop);
    return drop.isAccepted() && drop.dropAction() == Qt::CopyAction;
}

bool DragColumn(QWidget& owner, const QString& name, int delta)
{
    auto* panes = owner.findChild<QSplitter*>(name);
    if (!panes || !panes->handle(1)->isVisible() || !panes->handle(1)->isEnabled())
    {
        return false;
    }
    auto* handle = panes->handle(1);
    const int before = panes->sizes().first();
    const auto start = handle->mapToGlobal(handle->rect().center());
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseMove, QEvent::MouseButtonRelease})
    {
        const auto point = type == QEvent::MouseButtonPress ? start : start + QPoint(delta, 0);
        QMouseEvent event(type, handle->mapFromGlobal(point), point,
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(handle, &event);
    }
    QApplication::processEvents();
    return panes->sizes().first() == before + delta;
}

bool CheckInstallations(const QString& directory, const QString& cli)
{
    const auto profile = FilePath(directory + "/editions");
    const atri::Library library(profile / "atri.db");
    atri::Subject subject("bangumi", "12");
    subject.fields["original"] = "星空";
    const auto game = std::get<atri::Game>(library.Add("星空", "原版", "", "", subject));
    // 未安装的档案也能从一级入口选择时间同步。
    {
        atri::RemoteOptions options;
        options.kind = "local";
        const auto target = directory + "/sync-center";
        QDir().mkpath(target);
        if (std::holds_alternative<atri::Error>(
                atri::Sync(library.File()).Add("local", target.toStdString(), 3, true, options)))
        {
            return false;
        }
        LibraryWindow window(profile);
        window.show();
        window.findChild<QPushButton*>("openSyncCenter")->click();
        auto* dialog = window.findChild<QWidget*>("syncCenter");
        if (!dialog || !dialog->isVisible() || QApplication::activeModalWidget())
        {
            return false;
        }
        auto* table = dialog->findChild<QTableWidget*>("syncStateTable");
        auto* time = dialog->findChild<QCheckBox*>("syncPlaytime");
        auto* saves = dialog->findChild<QCheckBox*>("syncSaves");
        auto* run = dialog->findChild<QPushButton*>("primary");
        bool accessible = table && !table->isVisible() && time && time->isChecked() && saves &&
                          !saves->isChecked() && run->isEnabled();
        time->click();
        accessible &= !run->isEnabled();
        saves->click();
        accessible &= run->isEnabled() && !time->isChecked();
        dialog->findChild<QPushButton*>("syncDetails")->click();
        accessible &= table->isVisible() && table->rowCount() == 1;
        window.findChild<QPushButton*>("navigateBack")->click();
        if (!accessible)
        {
            return false;
        }
        // 未安装作品也能从封面进入主页，双击不应再把启动事件交给游戏库。
        window.show();
        window.activateWindow();
        window.resize(1200, 720);
        QApplication::processEvents();
        if (!DragColumn(window, "navigationPanes", 64))
        {
            return false;
        }
        auto* games = window.findChild<QListWidget*>("libraryGames");
        auto* cover = window.findChild<QWidget*>("detailCover");
        bool launched = false;
        QObject::connect(games, &QListWidget::itemActivated, &window,
                         [&]
                         {
                             launched = true;
                         });
        const auto mouse = [](QWidget* target, QPoint point, QEvent::Type type)
        {
            QMouseEvent event(type, point, target->mapToGlobal(point), Qt::LeftButton,
                              type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                              Qt::NoModifier);
            QApplication::sendEvent(target, &event);
            QApplication::processEvents();
        };
        for (const auto* layout : {"covers", "list", "split"})
        {
            window.findChild<QPushButton*>(layout)->click();
            QApplication::processEvents();
            if (!DragColumn(window, "libraryPanes", -36))
            {
                return false;
            }
            const auto width = window.findChild<QScrollArea*>("gameDetails")->width();
            const auto height = cover->height();
            const auto point = games->visualItemRect(games->currentItem()).center();
            mouse(games->viewport(), point, QEvent::MouseButtonPress);
            mouse(games->viewport(), point, QEvent::MouseButtonRelease);
            if (!games->isVisible() || !games->currentItem()->isSelected())
            {
                return false;
            }
            mouse(games->viewport(), point, QEvent::MouseButtonDblClick);
            if (launched || games->isVisible() || !cover->isVisible() || cover->height() <= height)
            {
                return false;
            }
            QKeyEvent back(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
            QApplication::sendEvent(&window, &back);
            QApplication::processEvents();
            if (!games->isVisible() || window.findChild<QScrollArea*>("gameDetails")->width() != width ||
                games->currentItem()->data(Qt::UserRole).toString().toStdString() != game.id)
            {
                return false;
            }
        }
        window.findChild<QPushButton*>("openHome")->click();
        QApplication::processEvents();
        auto* home = window.findChild<QPushButton*>("homeGame");
        const auto point = home->rect().center();
        mouse(home, point, QEvent::MouseButtonPress);
        mouse(home, point, QEvent::MouseButtonRelease);
        if (!home->isVisible() || cover->isVisible())
        {
            return false;
        }
        mouse(home, point, QEvent::MouseButtonDblClick);
        if (!cover->isVisible() || games->isVisible() || launched)
        {
            return false;
        }
    }
    const auto installed = std::get<atri::Game>(library.Install(game.id, "新版", FilePath(cli), 1));
    // 两个入口用同一安装实例预览时间。即使没有配置存档，也应得到相同计划且取消不建立关联。
    const auto preview = [&](bool center, bool all = false)
    {
        QDialog parent;
        auto* page = center ? CreateSyncPage(parent, library.File()) : nullptr;
        QString summary;
        QTimer watch;
        QObject::connect(&watch, &QTimer::timeout, &parent,
                         [&]
                         {
                             auto* active = QApplication::activeModalWidget();
                             if (auto* prompt = qobject_cast<QMessageBox*>(active))
                             {
                                 if (prompt->defaultButton() == prompt->button(QMessageBox::Cancel) &&
                                     prompt->text().contains("星空") && prompt->text().contains("仅会话") &&
                                     !prompt->text().contains("淘汰"))
                                 {
                                     summary = prompt->text();
                                 }
                                 prompt->reject();
                             }
                             else if (active && active->isEnabled() && (!page || page->isEnabled()))
                             {
                                 active->close();
                             }
                         });
        QTimer::singleShot(0, &parent,
                           [&]
                           {
                               auto* dialog = QApplication::activeModalWidget();
                               if (center && !all)
                               {
                                   // 同一目标沿用上次选择。恢复仅时间，再比较两个入口的计划。
                                   auto* time = dialog->findChild<QCheckBox*>("syncPlaytime");
                                   auto* saves = dialog->findChild<QCheckBox*>("syncSaves");
                                   if (!saves->isChecked() || time->isChecked())
                                   {
                                       dialog->close();
                                       return;
                                   }
                                   saves->click();
                                   time->click();
                                   auto* table = dialog->findChild<QTableWidget*>("syncStateTable");
                                   auto* scope = dialog->findChild<QComboBox*>("syncSelection");
                                   scope->setCurrentIndex(scope->findData("installation"));
                                   table->selectRow(
                                       table->findItems("新版", Qt::MatchExactly).front()->row());
                               }
                               watch.start(10);
                               dialog->findChild<QPushButton*>("primary")->click();
                           });
        if (center)
        {
            parent.exec();
        }
        else
        {
            const auto& edition = installed.editions.front().installations.empty()
                                      ? installed.editions.back()
                                      : installed.editions.front();
            ManageSync(parent, library.File(), edition.installations.front().id, edition.id, game.id, "local",
                       "sessions");
        }
        return summary;
    };
    const auto plan = preview(true);
    if (plan.isEmpty() || plan != preview(false) ||
        !std::get<atri::Sync::Json>(atri::Sync(library.File()).List()).front().at("bindings").empty())
    {
        return false;
    }
    // 目标已确认后，用真实时间修订检验快捷入口。任何多余弹窗都会被上面的 watch 取消。
    atri::SyncRequest initial;
    initial.remote = "local";
    initial.selection = "all";
    initial.modules = "sessions";
    initial.confirmed = true;
    const atri::Sync service(library.File());
    atri::Playtime clock(library.File());
    atri::ProcessGroups sample;
    sample[installed.editions.front().id].insert("28:100");
    if (std::holds_alternative<atri::Error>(service.Run(initial)) ||
        std::holds_alternative<atri::Error>(clock.Sample(sample, 1000)) ||
        std::holds_alternative<atri::Error>(clock.Sample(atri::ProcessGroups(), 8000)))
    {
        return false;
    }
    if (std::get<atri::Sessions>(clock.List(game.id)).size() != 1)
    {
        return false;
    }
    preview(true, true);
    const auto remaining = std::get<atri::Sync::Json>(service.Status("local"));
    for (const auto& item : remaining)
    {
        if (!item.at("saves").at("last_sync").is_null() || item.at("sessions").at("upload") != 0)
        {
            return false;
        }
    }
    const auto covers = PathText(profile);
    const auto gameId = QString::fromStdString(game.id);
    const auto alpha = [&](const atri::Game& entry)
    {
        return ScaledCover(covers, entry, QSize(60, 80)).toImage().pixelColor(30, 40).alpha();
    };
    auto missing = game;
    missing.editions.front().installations.emplace_back("", "", (directory + "/missing.exe").toStdString(),
                                                        "");
    // 未登记、路径失效与同一作品另有可用版本，共用一张原始封面。
    QImage art(60, 80, QImage::Format_ARGB32);
    art.fill(Qt::red);
    if (!SaveCover(covers, gameId, art) || std::abs(alpha(game) - 128) > 1 ||
        std::abs(alpha(missing) - 128) > 1 || alpha(installed) != 255)
    {
        return false;
    }
    art.fill(Qt::transparent);
    QPainter painter(&art);
    PaintCover(painter, art.rect(), Cover(covers, gameId), CoverOpacity(game));
    painter.end();
    if (std::abs(art.pixelColor(30, 40).alpha() - 128) > 1)
    {
        return false;
    }
    const auto started = std::get<atri::Game>(library.Show(game.id));
    if (started.status != "playing" || started.revision != installed.revision + 1)
    {
        return false;
    }
    auto expectedRevision = started.revision + 2;
    const auto confirm = []
    {
        auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        prompt->button(QMessageBox::Yes)->click();
    };
    const auto program = directory + "/original.exe";
    if (!QFile::copy(cli, program))
    {
        return false;
    }
    QString selected;
    {
        LibraryWindow window(profile);
        auto* choices = window.findChild<QComboBox*>("installations");
        choices->setCurrentIndex(choices->findText("原版", Qt::MatchStartsWith));
        if (choices->count() != 2 || choices->currentData().isValid() ||
            choices->currentData(Qt::UserRole + 1).toString().toStdString() != game.editions.front().id)
        {
            return false;
        }
        QTimer::singleShot(0, &window,
                           [&]
                           {
                               auto* dialog = QApplication::activeModalWidget();
                               auto* edition = dialog->findChild<QComboBox*>("linkEdition");
                               auto* path = dialog->findChild<QLineEdit*>("linkProgram");
                               const auto url = QUrl::fromLocalFile(program);
                               if (!DropFiles(*edition->lineEdit(), {url}) ||
                                   DropFiles(*dialog, {QUrl::fromLocalFile(PathText(library.File()))}) ||
                                   DropFiles(*path, {url, QUrl::fromLocalFile(cli)}) ||
                                   path->text() != QDir::toNativeSeparators(program) ||
                                   edition->currentText() != "原版")
                               {
                                   dialog->close();
                                   return;
                               }
                               dialog->findChild<QPushButton*>("primary")->click();
                           });
        window.findChild<QAction*>("game.install")->trigger();
        selected = choices->currentData().toString();
        if (selected.isEmpty() ||
            QFileInfo(choices->currentData(Qt::ToolTipRole).toString()) != QFileInfo(program))
        {
            return false;
        }
        QDir().mkpath(directory + "/savedata");
        const atri::Saves saves(library.File());
        const auto info = std::get<atri::Saves::Json>(saves.Rules(selected.toStdString(), true));
        bool explicitChoice = false;
        QTimer::singleShot(
            0, &window,
            [&]
            {
                auto* dialog = QApplication::activeModalWidget();
                auto* roots = dialog->findChild<QListWidget*>("saveRoots");
                auto* candidates = dialog->findChild<QComboBox*>("saveCandidates");
                const bool empty = roots->count() == 0 && candidates->currentIndex() < 0;
                candidates->setCurrentIndex(candidates->findText("savedata", Qt::MatchContains));
                dialog->findChild<QPushButton*>("selectCandidate")->click();
                auto* versions = dialog->findChild<QPushButton*>("compatibleEditions")->menu();
                explicitChoice = empty && roots->count() == 1 && versions->actions().size() == 1 &&
                                 !versions->actions().front()->isChecked();
                versions->actions().front()->trigger();
#ifdef Q_OS_WIN
                explicitChoice = explicitChoice && CheckSaveMonitor(*dialog, directory, program, false);
#endif
                dialog->close();
            });
        if (EditSaveRules(window, saves, info, program) || !explicitChoice ||
            !std::get<atri::Saves::Json>(saves.Rules(selected.toStdString())).at("rules").is_null())
        {
            return false;
        }
#ifdef Q_OS_WIN
        // 第一次只保存了单个槽位。重开编辑器，替换为整个目录，同时保留另一条规则。
        using Json = atri::Saves::Json;
        const auto id = selected.toStdString();
        const auto wrong = Json::parse(R"({"schema_version":1,"roots":[
            {"id":"keep","base":"game","path":"savedata"},
            {"id":"slot","base":"game","kind":"file","path":"Save_Data/save01.dat"}]})");
        const auto configured = std::get<Json>(saves.Configure(id, wrong, info.at("revision"), false, true));
        const auto saved = std::get<Json>(saves.Rules(id, true));
        QTimer::singleShot(0, &window,
                           [&]
                           {
                               auto* dialog = QApplication::activeModalWidget();
                               if (CheckSaveMonitor(*dialog, directory, program, true) &&
                                   std::get<Json>(saves.Rules(id)).at("rules") == configured.at("rules"))
                               {
                                   QTimer::singleShot(0, dialog, confirm);
                                   dialog->findChild<QPushButton*>("primary")->click();
                               }
                               dialog->close();
                           });
        if (!EditSaveRules(window, saves, saved, program))
        {
            return false;
        }
        const auto roots = std::get<Json>(saves.Rules(id)).at("rules").at("roots");
        if (roots.size() != 2 || roots.front() != wrong.at("roots").front() ||
            roots.back().at("kind") != "directory" || roots.back().at("path") != "Save_Data")
        {
            return false;
        }
        expectedRevision += 2;
#endif
        choices->setCurrentIndex(1 - choices->currentIndex());
        choices->setCurrentIndex(choices->findData(selected));
    }
#ifdef Q_OS_WIN
    QSettings(PathText(profile / "desktop.ini"), QSettings::IniFormat).setValue("tray", true);
    atri::Playtime monitor(library.File());
    atri::ProcessGroups active;
    active[game.editions.front().id].insert("27:100");
    if (!std::get<bool>(monitor.Sample(active, 1000)) ||
        !std::get<bool>(monitor.Sample(atri::ProcessGroups(), 2000)))
    {
        return false;
    }
#endif
    LibraryWindow reopened(profile);
    auto* choices = reopened.findChild<QComboBox*>("installations");
    if (choices->currentData() != selected)
    {
        return false;
    }
    QTimer::singleShot(0, &reopened, confirm);
    reopened.findChild<QAction*>("game.unlink")->trigger();
    const auto after = std::get<atri::Game>(library.Show(game.id));
#ifdef Q_OS_WIN
    auto* resume = reopened.findChild<QAction*>("trayResume");
    auto* menu = qobject_cast<QMenu*>(resume->parent());
    menu->aboutToShow();
    if (!resume->isEnabled() || resume->text().contains("星空") ||
        resume->data().toString().toStdString() != game.id)
    {
        return false;
    }
    atri::PrivacyRequest hide;
    hide.action = "hide";
    hide.game = game.id;
    hide.revision = after.revision;
    hide.confirmed = true;
    if (std::holds_alternative<atri::Error>(atri::Privacy(library.File(), hide, "test-only")))
    {
        return false;
    }
    menu->aboutToShow();
    if (resume->isEnabled() || resume->data().isValid())
    {
        return false;
    }
#endif
    return choices->count() == 2 && !choices->currentData().isValid() && QFile::exists(program) &&
           after.editions.size() == installed.editions.size() && after.revision == expectedRevision &&
           choices->currentData(Qt::UserRole + 1).toString().toStdString() == game.editions.front().id;
}

bool CheckCrop(LibraryWindow& window, const QString& directory, const QString& id)
{
    QImage original(320, 180, QImage::Format_RGB32);
    original.fill(Qt::blue);
    original.setPixelColor(230, 90, Qt::red);
    QPainter(&original).fillRect(140, 90, 40, 30, Qt::red);
    QFile file(CoverPath(directory, id));
    if (!SaveCover(directory, id, original) || !file.open(QIODevice::ReadOnly))
    {
        return false;
    }
    const auto bytes = file.readAll();
    file.close();
    for (int step = 0; step < 2; ++step)
    {
        QTimer::singleShot(0, &window,
                           [step]
                           {
                               auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                               if (step == 0)
                               {
                                   dialog->findChild<QComboBox*>("aspect")->setCurrentText("1:1");
                                   dialog->findChild<QSlider*>("zoom")->setValue(200);
                                   dialog->findChild<QSlider*>("x")->setValue(100);
                                   dialog->findChild<QSlider*>("y")->setValue(100);
                               }
                               else
                               {
                                   dialog->findChild<QPushButton*>("resetCrop")->click();
                               }
                               dialog->accept();
                           });
        window.findChild<QPushButton*>("editCover")->click();
        const auto image = Cover(directory, id).toImage();
        if (step == 0 && (image.size() != QSize(90, 90) || image.pixelColor(0, 0) != Qt::red))
        {
            return false;
        }
    }
    // 单色封面无法区分滚动和原地裁剪。用标题位移推算红蓝分界线，检查两侧的像素。
    auto* details = window.findChild<QScrollArea*>("gameDetails");
    details->setMaximumHeight(320);
    QApplication::processEvents();
    auto* view = details->viewport();
    auto* cover = view->findChild<QWidget*>("detailCover");
    auto* title = view->findChild<QLabel*>("title");
    if (!cover || !title)
    {
        return false;
    }
    const auto center = cover->mapTo(view, cover->rect().center());
    const int top = title->mapTo(view, QPoint()).y();
    const auto wheel = [&](int angle)
    {
        QWheelEvent event(center, view->mapToGlobal(center), QPoint(), QPoint(0, angle), Qt::NoButton,
                          Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view, &event);
        QApplication::processEvents();
        const int offset = top - title->mapTo(view, QPoint()).y();
        const auto point = view->mapTo(&window, center - QPoint(0, offset));
        auto strip = window.screen()->grabWindow(window.winId(), point.x(), point.y() - 6, 1, 13);
        if (strip.isNull())
        {
            // 高缩放时离屏插件可能把窗口右侧裁掉，改从控件取同一段像素。
            strip = window.grab(QRect(point.x(), point.y() - 6, 1, 13));
        }
        const auto pixels = strip.toImage();
        const auto above = pixels.pixelColor(0, 0);
        const auto below = pixels.pixelColor(0, pixels.height() - 1);
        return offset == details->verticalScrollBar()->value() && above.blue() > above.red() &&
               below.red() > below.blue();
    };
    const auto scrolled = wheel(-120) && details->verticalScrollBar()->value() > 0;
    const auto restored = wheel(120) && details->verticalScrollBar()->value() == 0;
    details->setMaximumHeight(QWIDGETSIZE_MAX);
    return scrolled && restored && Cover(directory, id).size() == original.size() &&
           file.open(QIODevice::ReadOnly) && file.readAll() == bytes;
}

std::string PreviewPng(const QSize& size, Qt::GlobalColor color);

bool CheckBatch(const QString& directory)
{
    using namespace atri;
    const Library library(FilePath(directory + "/batch/atri.db"));
    std::vector<BatchItem> items(2);
    items[0].game = std::get<Game>(library.Add("A")).id;
    items[1].game = std::get<Game>(library.Add("B")).id;
    auto first = std::make_shared<std::atomic<int>>(0);
    auto offline = std::make_shared<std::atomic<bool>>(true);
    ImportSources sources;
    sources.search = [first, offline](const std::string& site, const std::string& title) -> Result<Subjects>
    {
        if (title == "A")
        {
            ++*first;
        }
        else if (offline->exchange(false))
        {
            return Error(15, "SOURCE_TIMEOUT", "timeout");
        }
        return Subjects(1, Subject(site, title == "A" ? "1" : "2"));
    };
    sources.fetch = [](const std::string& site, const std::string& id)
    {
        Subject subject(site, id);
        subject.fields["description"] = "fixed";
        return subject;
    };
    int step = 0;
    QTimer tick, timeout;
    QObject::connect(&tick, &QTimer::timeout,
                     [&]
                     {
                         auto* dialog = QApplication::activeModalWidget();
                         auto* table = dialog->findChild<QTableWidget*>("batchResults");
                         auto* save = dialog->findChild<QPushButton*>("batchConfirm");
                         auto* retry = dialog->findChild<QPushButton*>("batchRetry");
                         if (step == 0)
                         {
                             auto* menu = dialog->findChild<QMenu*>("batchSites");
                             menu->actions().first()->setChecked(true);
                             dialog->findChild<QPushButton*>("batchLookup")->click();
                         }
                         else if (!save->isEnabled())
                         {
                             return;
                         }
                         else if (step == 1 && retry->isEnabled() &&
                                  table->item(0, 0)->checkState() == Qt::Unchecked)
                         {
                             table->item(0, 0)->setCheckState(Qt::Checked);
                             save->click();
                         }
                         else if (step == 2 && retry->isEnabled())
                         {
                             retry->click();
                             dialog->findChild<QPushButton*>("batchStop")->click();
                             retry->click();
                         }
                         else if (step == 3 && !retry->isEnabled())
                         {
                             table->item(1, 0)->setCheckState(Qt::Checked);
                             save->click();
                         }
                         else if (step == 4)
                         {
                             dialog->close();
                         }
                         else
                         {
                             return;
                         }
                         ++step;
                     });
    QObject::connect(&timeout, &QTimer::timeout,
                     []
                     {
                         QApplication::activeModalWidget()->close();
                     });
    tick.start(15);
    timeout.start(4000);
    ReviewBatch(nullptr, library, items, sources);
    if (step != 5 || *first != 1 || std::get<Game>(library.Show(items[0].game)).revision != 2 ||
        !std::get<Metadata>(library.GetMetadata(items[1].game)).fields.contains("description"))
    {
        return false;
    }

    // 同一批次逐行验证空结果换词、命中即停、失败不换词和手填标题。
    std::vector<BatchItem> scan(5);
    scan[0].title = "Original";
    scan[0].steam = true;
    scan[0].program =
        FilePath(directory + "/steamapps/common/[20231224] 星空【星光汉化组】/client/星光_CHS.exe");
    scan[1].title = "Sky";
    scan[1].program = FilePath(directory + "/星夜/Sky.exe");
    scan[2].title = "Failed";
    scan[2].program = FilePath(directory + "/超时/Failed.exe");
    scan[3].title = "手填";
    scan[4].title = "Stars";
    scan[4].program = FilePath(directory + "/繁星/Stars.exe");
    auto terms = std::make_shared<QStringList>();
    sources.search = [terms](const std::string& site, const std::string& title) -> Result<Subjects>
    {
        terms->append(QString::fromStdString(title));
        if (title == "超时" && site == "bangumi")
        {
            return Error(15, "SOURCE_TIMEOUT", "timeout");
        }
        const bool found = title == "星夜" || (title == "繁星" && site == "bangumi");
        return found ? Subjects(1, Subject(site, "1")) : Subjects();
    };
    tick.stop();
    timeout.stop();
    const auto lookup = [&](BatchReview& review, const QString& site)
    {
        QEventLoop loop;
        review.busyChanged = [&](bool busy)
        {
            if (!busy)
            {
                loop.quit();
            }
        };
        QList<int> rows;
        for (int i = 0; i < review.Table().rowCount(); ++i)
        {
            rows.append(i);
        }
        review.Match(rows, site);
        if (site == "mixed")
        {
            for (auto* action : review.findChild<QMenu*>("batchSites")->actions())
            {
                const auto key = action->data().toString();
                action->setChecked(key == "bangumi" || key == "hikarinagi");
            }
            review.findChild<QPushButton*>("batchLookup")->click();
        }
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        loop.exec();
        review.busyChanged = {};
    };
    BatchReview mixed(nullptr, library, scan, false, sources);
    lookup(mixed, "mixed");
    if (!mixed.Ready(1) || mixed.SubjectsFor(1).size() != 2 ||
        *terms != (QStringList() << "星空" << "星空" << "星光" << "星光" << "Original" << "Original"
                                 << "星夜" << "星夜" << "超时" << "超时" << "手填" << "手填" << "繁星"
                                 << "繁星"))
    {
        return false;
    }

    // 快速匹配直接开始预览，同名歧义和详情冲突不能随精确匹配一起勾选。
    std::vector<BatchItem> quick(3);
    quick[0].title = "Sky";
    // 混合目录中的 Steam 作品也只向当前选择的站点检索和请求详情。
    quick[0].steam = true;
    quick[0].edition = "Steam";
    quick[0].program = FilePath(directory + "/steamapps/common/Sky/Launcher.exe");
    quick[1].title = "同名";
    quick[2].title = "星光";
    ImportSources online(MetadataLanguage::Chinese);
    online.search = [](const std::string& site, const std::string& title)
    {
        if (site != "hikarinagi")
        {
            return Subjects();
        }
        Subject hit(site, title == "Sky" ? "1" : "2");
        hit.fields["original"] = title;
        hit.fields["cover"] = "search";
        Subjects hits(1, hit);
        if (title == "同名")
        {
            hit.external_id = "3";
            hit.fields["cover"] = "other";
            hits.push_back(hit);
        }
        return hits;
    };
    online.fetch = [](const std::string& site, const std::string& id)
    {
        Subject item(site, id);
        item.fields["original"] = id == "1" ? "Sky" : "同名";
        item.fields["name_cn"] = "星空";
        if (id == "1")
        {
            item.fields["cover"] = "detail";
        }
        return item;
    };
    auto images = std::make_shared<std::atomic<int>>(0);
    online.cover = [images](const std::string& url)
    {
        ++*images;
        return PreviewPng(QSize(240, 320), url == "detail"   ? Qt::blue
                                           : url == "search" ? Qt::red
                                                             : Qt::green);
    };
    BatchReview single(nullptr, library, quick, false, online);
    single.resize(1050, 440);
    single.show();
    if (!DragColumn(single, "scanPanes", -80))
    {
        return false;
    }
    auto& table = single.Table();
    table.setCurrentCell(0, 0);
    lookup(single, "hikarinagi");
    auto* cover = single.findChild<QLabel*>("batchCover");
    const auto shows = [&](Qt::GlobalColor color)
    {
        QDeadlineTimer deadline(2000);
        while (cover->pixmap().isNull() && !deadline.hasExpired())
        {
            QApplication::processEvents(QEventLoop::WaitForMoreEvents, 10);
        }
        return !cover->isHidden() && cover->pixmap().size() == QSize(240, 320) &&
               cover->pixmap().toImage().pixelColor(0, 0) == color;
    };
    if (!shows(Qt::blue))
    {
        return false;
    }
    table.setCurrentCell(1, 0);
    if (!shows(Qt::red) || single.SubjectsFor(1).front().fields.contains("cover"))
    {
        return false;
    }
    const auto boxes = single.findChildren<QComboBox*>("batchCandidates");
    const auto active = std::ranges::find_if(boxes, &QWidget::isVisible);
    if (active == boxes.end() || !(*active)->itemIcon(2).isNull())
    {
        return false;
    }
    auto* box = *active;
    box->showPopup();
    QDeadlineTimer limit(2000);
    while (box->itemIcon(2).isNull() && !limit.hasExpired())
    {
        QApplication::processEvents(QEventLoop::WaitForMoreEvents, 10);
    }
    box->hidePopup();
    if (box->itemIcon(1).isNull() || box->itemIcon(2).isNull())
    {
        return false;
    }
    box->setCurrentIndex(2);
    box->activated(2);
    if (!shows(Qt::green) || *images != 3 || !single.Ready(1) ||
        single.SubjectsFor(1).front().external_id != "3")
    {
        return false;
    }
    return single.Ready(0) && single.SubjectsFor(0).front().source == "hikarinagi" &&
           table.item(0, 0)->text() == "星空" && table.item(0, 0)->checkState() == Qt::Checked &&
           table.item(1, 0)->checkState() == Qt::Unchecked && table.item(2, 0)->checkState() == Qt::Unchecked;
}

std::string PreviewPng(const QSize& size, Qt::GlobalColor color)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    QBuffer bytes;
    bytes.open(QIODevice::WriteOnly);
    image.save(&bytes, "PNG");
    return bytes.data().toStdString();
}

bool CheckMetadataCovers(const QString& directory)
{
    using namespace atri;
    const Library library(FilePath(directory + "/atri.db"));
    const auto game = std::get<Game>(library.Add("星空"));
    Subject first("bangumi", "1"), second("vndb", "v42");
    first.fields["cover"] = "red";
    second.fields["cover"] = "green";
    auto info = std::get<Metadata>(library.ApplySubjects(game.id, {first, second}, game.revision, true));
    info = std::get<Metadata>(library.EditField(game.id, "cover", "red", info.revision));
    const auto id = QString::fromStdString(game.id);
    if (!SaveCover(directory, id, DecodeCover(PreviewPng(QSize(90, 120), Qt::blue))))
    {
        return false;
    }
    MetadataRequests sources;
    sources.fetch = [](const auto& site, const auto& key)
    {
        Subject detail(site, key);
        detail.fields["cover"] = "new";
        return detail;
    };
    auto calls = std::make_shared<std::atomic<int>>(0);
    sources.cover = [calls](const std::string& url)
    {
        ++*calls;
        return PreviewPng(url == "new" ? QSize(160, 90) : QSize(90, 120),
                          url == "green" ? Qt::green : Qt::red);
    };
    // 扫描入库后逐张补图，已有封面和过期的修订都不应发出请求。
    Subject cover("bangumi", "2");
    cover.fields["cover"] = "red";
    const auto imported = std::get<Game>(library.Add("星夜", "默认版", {}, {}, cover));
    QEventLoop done;
    QWidget owner;
    ImportCovers queue(library, sources,
                       [&done]
                       {
                           done.quit();
                       });
    queue.games.emplaceBack(game.id, info.revision);
    queue.games.emplaceBack(imported.id, imported.revision + 1);
    queue.games.emplaceBack(imported.id, imported.revision);
    queue.LoadNext(owner);
    QTimer::singleShot(2500, &done, &QEventLoop::quit);
    done.exec();
    if (calls->exchange(0) != 1 ||
        Cover(directory, QString::fromStdString(imported.id)).toImage().pixelColor(0, 0) != Qt::red)
    {
        return false;
    }
    int step = 0;
    QTimer check;
    QObject::connect(
        &check, &QTimer::timeout,
        [&]
        {
            auto* dialog = QApplication::activeModalWidget();
            auto* use = dialog->findChild<QPushButton*>("useMetadataCover");
            const auto image = dialog->findChild<QLabel*>("metadataCoverPreview")->pixmap().toImage();
            const auto local = dialog->findChild<QLabel*>("metadataCover")->pixmap().toImage();
            if (!step && !use->isEnabled() && !calls->load() && local.pixelColor(0, 0) == Qt::blue)
            {
                ++step;
                auto* pages = dialog->findChild<QTabWidget*>("metadataPages");
                auto* field = dialog->findChild<QComboBox*>("metadataField");
                auto* editor = dialog->findChild<QPlainTextEdit*>("metadataEditor");
                const auto original = editor->toPlainText();
                editor->setPlainText("未保存的简介");
                field->setCurrentIndex(field->findData("cover"));
                pages->setCurrentIndex(1);
                pages->setCurrentIndex(0);
                field->setCurrentIndex(field->findData("description"));
                auto* site = dialog->findChild<QComboBox*>("metadataSource");
                if (editor->toPlainText() != "未保存的简介" || site->currentData() != "hikarinagi")
                {
                    step = -1;
                    dialog->close();
                    return;
                }
                editor->setPlainText(original);
                pages->setCurrentIndex(2);
                if (!DragColumn(*dialog, "coverPanes", 42))
                {
                    step = -1;
                    dialog->close();
                    return;
                }
                site->setCurrentIndex(site->findData("vndb"));
            }
            else if (step == 1 && use->isEnabled() && image.pixelColor(0, 0) == Qt::green &&
                     local.pixelColor(0, 0) == Qt::blue)
            {
                ++step;
                auto* field = dialog->findChild<QComboBox*>("metadataField");
                field->setCurrentIndex(field->findData("cover"));
                auto* copy = dialog->findChild<QComboBox*>("metadataCopy");
                copy->setCurrentIndex(copy->findData("red"));
                copy->activated(copy->currentIndex());
            }
            else if (step == 2 && use->isEnabled() && image.pixelColor(0, 0) == Qt::red)
            {
                // 重新选取已预览的绿图并保存，随后查看新条目，关闭时不采用新图。
                ++step;
                auto* choices = dialog->findChild<QComboBox*>("metadataCoverSource");
                choices->setCurrentIndex(choices->findData("vndb"));
                use->click();
                dialog->findChild<QPushButton*>("metadataFetch")->click();
            }
            else if (step == 3 && use->isEnabled() && image.size() == QSize(160, 90) &&
                     local.pixelColor(0, 0) == Qt::green)
            {
                ++step;
                dialog->close();
            }
        });
    check.start(10);
    QTimer::singleShot(3500, &check,
                       []
                       {
                           QApplication::activeModalWidget()->close();
                       });
    ReviewMetadata(nullptr, library, info, "星空", sources);
    const auto after = std::get<Metadata>(library.GetMetadata(game.id));
    return step == 4 && *calls == 3 && after.revision == info.revision && after.fields.at("cover").locked &&
           after.fields.at("cover").value == "red" &&
           Cover(directory, id).toImage().pixelColor(0, 0) == Qt::green;
}

bool CheckImport(const QString& directory)
{
    const auto folder = directory + "/Starry Sky";
    if (!QDir().mkpath(folder + "/bin"))
    {
        return false;
    }
    const auto program = folder + "/Starry Sky.exe";
    QFile fixture(program);
    if (!fixture.open(QIODevice::WriteOnly))
    {
        return false;
    }
    fixture.write("fixture");
    fixture.close();
    if (!fixture.copy(folder + "/Launcher.exe"))
    {
        return false;
    }
    QSettings settings(directory + "/desktop.ini", QSettings::IniFormat);
    const atri::Library library(FilePath(directory + "/atri.db"));
    bool initial = false;
    QTimer::singleShot(0, &settings,
                       [&]
                       {
                           auto* dialog = QApplication::activeModalWidget();
                           auto* source = dialog->findChild<QComboBox*>("importSource");
                           const auto* sites = dialog->findChild<QPushButton*>("importSites")->menu();
                           QSet<QString> checked;
                           for (const auto* site : sites->actions())
                           {
                               if (site->isChecked())
                               {
                                   checked.insert(site->data().toString());
                               }
                           }
                           initial = source->currentData() == "hikarinagi" &&
                                     checked == (QSet<QString>() << "hikarinagi" << "vndb");
                           source->setCurrentIndex(source->findData("offline"));
                           dialog->close();
                       });
    ImportGame(nullptr, library, settings, QString());
    if (!initial || settings.value("import/source") != "offline")
    {
        return false;
    }
    settings.setValue("import/sites", QStringList() << "bangumi" << "steam" << "vndb");
    const auto slow = std::make_shared<QSemaphore>();
    auto requests = std::make_shared<std::atomic<int>>(0);
    const auto terms = std::make_shared<QStringList>();
    ImportSources sources;
    sources.search = [slow, requests, terms](const std::string& site,
                                             const std::string& term) -> atri::Result<atri::Subjects>
    {
        if (site == "hikarinagi")
        {
            terms->append(QString::fromStdString(term));
            return atri::Subjects();
        }
        ++*requests;
        if (site == "steam")
        {
            return atri::Error(15, "SOURCE_TIMEOUT", "timeout");
        }
        atri::Subjects hits;
        if (site == "vndb")
        {
            slow->tryAcquire(1, 3000);
            hits.emplace_back(site, "v42").fields["original"] = "Sky";
        }
        else
        {
            hits.emplace_back(site, "1").fields["original"] = "Star";
            hits.emplace_back(site, "2").fields["original"] = "Sky";
        }
        return hits;
    };
    sources.fetch = [](const std::string& site, const std::string& id)
    {
        atri::Subject item(site, id);
        item.fields["original"] = id == "1" ? "Star" : "Sky";
        item.fields["cover"] = id;
        return item;
    };
    sources.cover = [](const std::string& id)
    {
        return PreviewPng(id == "1" ? QSize(120, 60) : QSize(60, 120), Qt::red);
    };
    int step = -4;
    QTimer check;
    QObject::connect(
        &check, &QTimer::timeout,
        [&]
        {
            auto* dialog = QApplication::activeModalWidget();
            if (!dialog)
            {
                return;
            }
            auto* source = dialog->findChild<QComboBox*>("importSource");
            auto* title = dialog->findChild<QLineEdit*>("importTitle");
            auto* list = dialog->findChild<QListWidget*>("importMatches");
            auto* progress = dialog->findChild<QLabel*>("importProgress");
            auto* programs = dialog->findChild<QComboBox*>("importPrograms");
            auto* query = dialog->findChild<QComboBox*>("importQuery");
            auto* search = dialog->findChild<QPushButton*>("importSearch");
            if (step == -4 && title->isVisible() && search->isEnabled())
            {
                if (source->currentData() == "steam" && requests->load() == 1 && terms->isEmpty())
                {
                    ++step;
                }
                dialog->close();
                return;
            }
            if (step == -3 && programs->isVisible() && programs->count() == 2 &&
                programs->currentIndex() == -1 && !title->isVisible() && !requests->load())
            {
                ++step;
                programs->setCurrentIndex(0);
                programs->activated(0);
            }
            if (step == -2 && title->isVisible() && source->currentData() == "offline" && !requests->load())
            {
                ++step;
                // 补入不同平台上不一定存在的产品名等候选，第四个名称只能手动使用。
                query->addItems(QStringList() << "Sky" << "星空" << "第四项");
                source->setCurrentIndex(source->findData("hikarinagi"));
            }
            if (step == -1 && search->isEnabled() && query->currentText() == "星空" &&
                *terms == (QStringList() << "Starry Sky" << "Sky" << "星空"))
            {
                ++step;
                query->setCurrentIndex(0);
                query->activated(0);
            }
            if (step == 0 && search->isEnabled() && terms->size() == 4 && terms->back() == "Starry Sky")
            {
                ++step;
                source->setCurrentIndex(source->findData("mixed"));
                search->click();
            }
            for (auto* label : dialog->findChildren<QLabel*>())
            {
                if (!label->property("candidateCover").toBool() || label->pixmap().isNull())
                {
                    continue;
                }
                if (step == 1 && list->currentRow() == 0 && label->pixmap().size() == QSize(120, 60))
                {
                    ++step;
                    title->setText("手填");
                    title->setModified(true);
                    list->setCurrentRow(1);
                    slow->release();
                }
                else if (step == 2 && list->count() == 3 && list->currentRow() == 1 &&
                         dialog->findChild<QPushButton*>("primary")->isEnabled() && title->text() == "手填" &&
                         progress->text().contains("timeout") && label->pixmap().size() == QSize(60, 120))
                {
                    ++step;
                    dialog->close();
                }
            }
        });
    check.start(10);
    QTimer::singleShot(4500, &check,
                       []
                       {
                           if (auto* active = QApplication::activeModalWidget())
                           {
                               active->close();
                           }
                       });
    const auto steam = directory + "/steamapps/common/Starry Sky";
    if (!QDir().mkpath(steam) || !QFile::copy(program, steam + "/Starry Sky.exe"))
    {
        return false;
    }
    settings.setValue("import/source", "hikarinagi");
    ImportGame(nullptr, library, settings, steam + "/Starry Sky.exe", sources);
    if (step != -3 || settings.value("import/source") != "hikarinagi")
    {
        return false;
    }
    *requests = 0;
    settings.setValue("import/source", "offline");
    const auto result = ImportGame(nullptr, library, settings, folder, sources);
    check.stop();
    if (step != 3 || !result.id.empty() || requests->load() != 3 || QFileInfo::exists(directory + "/atri.db"))
    {
        return false;
    }
    atri::Subject selected("bangumi", "2");
    selected.fields["original"] = "Sky";
    selected.references["vndb"] = "v42";
    LinkReview review(nullptr, sources, atri::DefaultSourceOrder(), selected, QImage(), "手填", true,
                      settings.fileName());
    review.Update("", QSet<QString>() << "vndb", atri::Subjects(1, atri::Subject("vndb", "v43")));
    auto* candidate = review.findChild<QCheckBox*>("vndb");
    QObject::disconnect(&check, nullptr, nullptr, nullptr);
    QObject::connect(&check, &QTimer::timeout,
                     [&]
                     {
                         if (candidate && candidate->isEnabled() && !candidate->isChecked())
                         {
                             candidate->click();
                         }
                         auto* confirm = review.findChild<QPushButton*>("primary");
                         if (review.Confirmed().size() == 2 && confirm->isEnabled())
                         {
                             confirm->click();
                         }
                     });
    check.start(10);
    QTimer::singleShot(2500, &review, &QDialog::reject);
    return review.exec() == QDialog::Accepted && review.Title() == "手填" &&
           review.Confirmed().back().external_id == "v42" && review.cover.size() == QSize(60, 120);
}

bool CheckScan(const QString& directory)
{
    const auto folder = directory + "/Starry Sky";
    const auto alternate = folder + "/Alternate.exe";
    const auto chinese = folder + "/Alternate_CHS.exe";
    if (!QFile::rename(folder + "/Launcher.exe", folder + "/bin/game.exe") ||
        !QFile::copy(folder + "/Starry Sky.exe", chinese) ||
        !QFile::copy(chinese, folder + "/bin/UnityCrashHandler64.exe"))
    {
        return false;
    }
    const auto profile = FilePath(directory + "/scan");
    QSettings(directory + "/scan/desktop.ini", QSettings::IniFormat).setValue("import/source", "offline");
    LibraryWindow window(profile);
    window.show();
    bool single = false, automatic = false, started = false, preview = false, imported = false,
         linked = false;
    const auto copy = directory + "/Starry Sky.exe";
    QTimer check;
    QObject::connect(
        &check, &QTimer::timeout,
        [&]
        {
            auto* dialog = QApplication::activeModalWidget();
            if (dialog && imported)
            {
                if (auto* path = dialog->findChild<QLineEdit*>("linkProgram"))
                {
                    linked = QFileInfo(path->text()) == QFileInfo(copy);
                    dialog->close();
                }
                else if (auto* link = dialog->findChild<QPushButton*>("linkExisting");
                         link && link->isVisible() && link->menu()->actions().size() == 1)
                {
                    link->menu()->actions().front()->trigger();
                }
                return;
            }
            if (auto* programs = dialog ? dialog->findChild<QComboBox*>("importPrograms") : nullptr)
            {
                auto* tools = dialog->findChild<QPushButton*>("importShowTools");
                if (single && tools->isVisible())
                {
                    auto* title = dialog->findChild<QLineEdit*>("importTitle");
                    bool pathShown = false;
                    for (auto* label : dialog->findChildren<QLabel*>())
                    {
                        pathShown |= label->isVisible() && label->text().contains("game.exe");
                    }
                    title->setText("手填");
                    tools->click();
                    automatic = pathShown && title->isVisible() && title->text() == "手填" &&
                                programs->count() == 2 && programs->currentIndex() == 0 &&
                                programs->currentText().startsWith("game.exe");
                    dialog->close();
                }
                else if (programs->isVisible())
                {
                    const bool rootOnly = programs->count() == 2 && tools->isVisible() &&
                                          programs->currentText() == "Alternate_CHS.exe";
                    tools->click();
                    single = rootOnly && programs->count() == 4 &&
                             programs->currentText() == "Alternate_CHS.exe" &&
                             QDir::fromNativeSeparators(programs->itemText(2)) == "bin/game.exe";
                    dialog->close();
                }
                return;
            }
            auto* table = dialog ? dialog->findChild<QTableWidget*>("scanResults") : nullptr;
            if (!table)
            {
                return;
            }
            auto* scan = dialog->findChild<QPushButton*>("scanLibrary");
            if (!started && scan->isEnabled())
            {
                auto* source = dialog->findChild<QComboBox*>("scanSource");
                if (table->rowCount() == 0)
                {
                    auto* manifests = dialog->findChild<QCheckBox*>("steamManifests");
                    manifests->setChecked(true);
                    if (source->currentData() != "steam")
                    {
                        dialog->close();
                        return;
                    }
                    manifests->setChecked(false);
                    scan->click();
                    return;
                }
                // 即使整批程序都位于 Steam 目录，普通扫描也不能覆盖界面显示的来源。
                if (table->rowCount() != 1 || dialog->findChild<QSpinBox*>("scanDepth")->value() != 1 ||
                    source->currentData() != "hikarinagi" || source->findData("mixed") < 0 ||
                    !DropFiles(*dialog, {QUrl::fromLocalFile(folder)}))
                {
                    dialog->close();
                    return;
                }
                started = true;
                source->setCurrentIndex(source->findData("mixed"));
                source->activated(source->currentIndex());
                dialog->findChild<QPushButton*>("scanAndMatch")->click();
                return;
            }
            if (!preview && dialog->findChild<QPushButton*>("batchLookup")->isVisible())
            {
                preview = table->rowCount() == 2 && table->item(0, 0)->text() == "Starry Sky";
                dialog->findChild<QPushButton*>("batchStop")->click();
            }
            auto* all = dialog->findChild<QCheckBox*>("scanIncludeTools");
            if (!started || table->rowCount() != (all->isChecked() ? 3 : 2))
            {
                return;
            }
            auto* choices = qobject_cast<QComboBox*>(table->cellWidget(0, 3));
            auto* pending = qobject_cast<QComboBox*>(table->cellWidget(1, 3));
            auto* apply = dialog->findChild<QPushButton*>("primary");
            table->selectAll();
            if (choices && choices->count() == 2 && choices->currentText() == "Starry Sky.exe" && pending &&
                pending->currentIndex() == -1 && apply->isEnabled() == all->isChecked() &&
                !dialog->findChild<QPushButton*>("matchSelection")->isEnabled())
            {
                if (!all->isChecked() && pending->count() == 2)
                {
                    all->setChecked(true);
                    scan->click();
                    return;
                }
                auto* tool = qobject_cast<QComboBox*>(table->cellWidget(2, 3));
                if (pending->count() != 3 || !tool || tool->currentIndex() != -1)
                {
                    dialog->close();
                    return;
                }
                table->selectRow(0);
                if (!apply->isEnabled())
                {
                    dialog->close();
                    return;
                }
                choices->setCurrentIndex(choices->findText("Alternate.exe"));
                choices->activated(choices->currentIndex());
                dialog->findChild<QPushButton*>("scanLocal")->click();
                const auto selected = apply->text();
                const auto pendingResult = table->item(1, 4)->text();
                table->selectAll();
                const bool stable = apply->isEnabled() && apply->text() == selected;
                table->clearSelection();
                const bool reviewed = apply->isEnabled() && apply->text() == selected;
                apply->click();
                imported = stable && reviewed && !choices->isEnabled() &&
                           table->item(0, 0)->text() == "Starry Sky" &&
                           table->item(1, 4)->text() == pendingResult;
            }
            dialog->close();
        });
    check.start(10);
    QTimer::singleShot(3500, &check,
                       []
                       {
                           if (auto* dialog = QApplication::activeModalWidget())
                           {
                               dialog->close();
                           }
                       });
    // 同一文件夹拖到主页时只选一个程序，显式扫描时才按两个目录列出。
    if (!DropFiles(window, {QUrl::fromLocalFile(folder)}) || !single ||
        !DropFiles(window, {QUrl::fromLocalFile(folder + "/bin")}) || !automatic ||
        !QFile::rename(chinese, alternate) || !QFile::copy(alternate, folder + "/bin/Launcher.exe") ||
        !QDir().mkpath(folder + "/tools") || !QFile::copy(alternate, folder + "/tools/setup.exe"))
    {
        return false;
    }
    window.Scan(directory + "/steamapps/common");
    // 同名程序只预填关联窗口，取消后不能新增作品或安装实例。
    if (!preview || !imported || !QFile::copy(alternate, copy) ||
        !QFile::setPermissions(copy, QFile::permissions(copy) | QFile::ExeOwner) ||
        !DropFiles(window, {QUrl::fromLocalFile(copy)}) || !linked)
    {
        return false;
    }
    const auto games = std::get<atri::Games>(atri::Library(profile / "atri.db").List());
    if (games.size() != 1 || games.front().title != "Starry Sky" || games.front().status != "unplayed" ||
        games.front().editions.size() != 1 || games.front().editions.front().installations.size() != 1 ||
        games.front().editions.front().installations.front().executable !=
            atri::Utf8(std::filesystem::canonical(FilePath(alternate))))
    {
        return false;
    }

    // 多个路径共用一个清单，离线偏好不受独立的扫描来源影响。
    const auto first = directory + "/Polar Dawn";
    const auto second = directory + "/Azure Night.exe";
    if (!QDir().mkpath(first) || !QFile::copy(copy, first + "/Polar Dawn.exe") || !QFile::copy(copy, second))
    {
        return false;
    }
    QObject::disconnect(&check, nullptr, nullptr, nullptr);
    bool cancelled = false, added = false;
    const auto files = QList<QUrl>() << QUrl::fromLocalFile(first) << QUrl::fromLocalFile(second);
    QObject::connect(&check, &QTimer::timeout,
                     [&]
                     {
                         auto* dialog = QApplication::activeModalWidget();
                         auto* table = dialog ? dialog->findChild<QTableWidget*>("scanResults") : nullptr;
                         if (!table)
                         {
                             return;
                         }
                         if (table->rowCount() == 0)
                         {
                             auto* scan = dialog->findChild<QPushButton*>("scanLibrary");
                             if (!cancelled && scan->isEnabled() && DropFiles(*dialog, files))
                             {
                                 scan->click();
                             }
                             return;
                         }
                         auto* add = dialog->findChild<QPushButton*>("primary");
                         if (!cancelled && table->rowCount() == 2)
                         {
                             table->item(0, 0)->setCheckState(Qt::Unchecked);
                             cancelled = add->text().contains("(1)");
                             dialog->close();
                             return;
                         }
                         if (!added && table->rowCount() == 2 &&
                             dialog->findChild<QComboBox*>("scanSource")->currentData() == "offline" &&
                             table->item(0, 0)->checkState() == Qt::Checked &&
                             table->item(1, 0)->checkState() == Qt::Checked)
                         {
                             table->selectRow(1);
                             added = add->isEnabled() && add->text().contains("(2)");
                             add->click();
                         }
                         dialog->close();
                     });
    window.Scan({});
    return cancelled && DropFiles(window, files) && added &&
           std::get<atri::Games>(atri::Library(profile / "atri.db").List()).size() == 3;
}
} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    if (BrandIcon().pixmap(36, 36).isNull())
    {
        return 34;
    }
    QTemporaryDir profile(QDir::tempPath() + "/ATRIBOX 星空-XXXXXX");
    if (!profile.isValid() || argc != 2)
    {
        return 1;
    }
    if (!CheckCoverGrid(profile.path()))
    {
        return 38;
    }
    if (!CheckMetadataCovers(profile.path() + "/metadata"))
    {
        return 40;
    }
    if (!CheckBatch(profile.path()) || !CheckImport(profile.path()) || !CheckScan(profile.path()))
    {
        return 19;
    }
    if (!CheckCloseAction(profile.path()))
    {
        return 39;
    }
    if (!CheckLanguage(profile.path()))
    {
        return 33;
    }
    const auto cli = app.arguments().at(1);
#ifdef Q_OS_WIN
    if (!CheckElevationCancel(profile.path(), cli))
    {
        return 44;
    }
    if (!CheckFirstBackup(profile.path(), cli))
    {
        return 41;
    }
    // 使用隔离目录，任何测试结果都不能改动实际的登录启动项。
    auto login = LoginShortcut::ForProfile(profile.path());
    login.user = profile.filePath("Startup/ATRIBOX-test.lnk");
    login.common = profile.filePath("common-ATRIBOX-test.lnk");
    if (login.arguments.isEmpty() || login.State() != LoginState::Off || !login.SetEnabled(true) ||
        login.State() != LoginState::On)
    {
        return 36;
    }
    const auto link = profile.filePath("game.lnk");
    const auto id = QStringLiteral("24b200e3-cdaf-4cac-adaf-07eab6091131");
    if (!CreateGameShortcut(link, profile.path(), id) || CreateGameShortcut(link, profile.path(), id) ||
        CreateGameShortcut(profile.filePath("bad.lnk"), profile.path(), "bad"))
    {
        return 36;
    }
    auto other = login;
    other.arguments.clear();
    auto monitor = LoginShortcut::ForProfile(profile.path(), LoginTarget::Monitor);
    if (monitor.arguments != login.arguments + " --monitor-only" ||
        monitor.user == LoginShortcut::ForProfile(profile.path() + "/other", LoginTarget::Monitor).user)
    {
        return 37;
    }
    monitor.user = profile.filePath("Startup/Monitor-test.lnk");
    monitor.common = profile.filePath("common-Monitor-test.lnk");
    if (!monitor.SetEnabled(true) || !login.SetEnabled(false) || monitor.State() != LoginState::On ||
        !login.SetEnabled(true) || !monitor.SetEnabled(false) || login.State() != LoginState::On)
    {
        return 37;
    }
    // 目录无法用作数据库。启动失败后下次登录不应再尝试。
    const auto failed =
        ChangeMonitoring(FilePath(profile.filePath("Startup")), monitor, atri::WorkerAction::Start);
    if (!std::holds_alternative<atri::Error>(failed) || monitor.State() != LoginState::Off)
    {
        return 37;
    }
    if (other.SetEnabled(false) || !QFile::copy(login.user, login.common) ||
        login.State() != LoginState::Duplicate || login.SetEnabled(false) || !login.RemoveDuplicate() ||
        login.State() != LoginState::AllUsers || login.SetEnabled(false) || !QFile::exists(login.common))
    {
        return 37;
    }
    const auto moved = profile.filePath(QFileInfo(QCoreApplication::applicationFilePath()).fileName());
    if (!QFile::remove(login.common) || !QFile::copy(link, moved) || !QFile::link(moved, other.user) ||
        !QFile::remove(moved) || login.SetEnabled(true) || other.State() != LoginState::Repairable ||
        !other.SetEnabled(true) || !other.SetEnabled(false))
    {
        return 37;
    }
#endif
    if (!CheckInstallations(profile.path(), cli))
    {
        return 35;
    }
    QProcess add;
    add.start(cli, QStringList() << "--data-dir" << profile.path() << "game" << "add" << "--title"
                                 << "星空" << "--executable" << cli);
    if (!add.waitForFinished(5000) || add.exitCode() != 0)
    {
        return 2;
    }

    const auto directory = FilePath(profile.path());
    const atri::Library metadataLibrary(directory / "atri.db");
    const auto metadataGames = std::get<atri::Games>(metadataLibrary.List());
    atri::Subject relatedSubject("nextmoe", "12");
    relatedSubject.fields["related"] = "关联作品甲\n关联作品乙\n关联作品甲";
    if (metadataGames.size() != 1 ||
        std::holds_alternative<atri::Error>(metadataLibrary.ApplySubject(
            metadataGames.front().id, relatedSubject, metadataGames.front().revision, true)))
    {
        return 30;
    }
#ifdef Q_OS_WIN
    const auto& presetLibrary = metadataLibrary;
    const auto games = std::get<atri::Games>(presetLibrary.List());
    if (games.size() != 1 || games.front().editions.front().installations.size() != 1)
    {
        return 27;
    }
    const auto installation = games.front().editions.front().installations.front().id;
    const atri::LaunchPresets presets(presetLibrary, installation);
    atri::LaunchPresets::Json definition;
    definition["name"] = "桌面审阅";
    definition["arguments"] = atri::LaunchPresets::Json::array({"--version"});
    definition["environment"] = {{"GAME_TEST_VALUE", "visible-in-review"}};
    const auto imported = presets.Import(definition, games.front().revision);
    if (std::holds_alternative<atri::Error>(imported))
    {
        return 28;
    }
    const auto presetId = std::get<atri::LaunchPresets::Json>(imported).at("id").get<std::string>();
    if (std::get<atri::LaunchPresets::Json>(presets.Show(presetId)).at("trusted"))
    {
        return 29;
    }
#endif
    LibraryWindow window(directory);
    window.show();
    app.processEvents();
    auto* items = window.findChild<QListWidget*>("libraryGames");
    auto* title = window.findChild<QLabel*>("title");
    auto* search = window.findChild<QLineEdit*>();
    auto* listButton = window.findChild<QPushButton*>("list");
    if (items->count() != 1 || items->viewMode() != QListView::IconMode || !listButton || !title ||
        title->text() != "星空" || !title->font().bold())
    {
        return 3;
    }
    // 分段按钮获得键盘焦点时不应挤宽工具行，窄窗口可能因此多换一行。
    const auto previousSize = listButton->sizeHint();
    listButton->setFocus(Qt::TabFocusReason);
    app.processEvents();
    if (listButton->sizeHint() != previousSize)
    {
        return 44;
    }
    // 在详情栏收起评价后，命令面板仍须能找到同一操作。
    bool reviewAvailable = false;
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           auto* panel = QApplication::activeModalWidget();
                           panel->findChild<QLineEdit*>()->setText("review.show");
                           auto* selected = panel->findChild<QListWidget*>("commands")->currentItem();
                           reviewAvailable = selected && selected->data(Qt::UserRole) == "review.show";
                           panel->close();
                       });
    QKeyEvent paletteKey(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier);
    QApplication::sendEvent(&window, &paletteKey);
    QKeyEvent release(QEvent::KeyRelease, Qt::Key_K, Qt::NoModifier);
    QApplication::sendEvent(&window, &release);
    auto* details = window.findChild<QScrollArea*>("gameDetails");
    auto* play = details->findChild<QPushButton*>("primary");
    if (!reviewAvailable || !play || !play->isVisible() ||
        play->mapTo(details->viewport(), play->rect().bottomLeft()).y() >= details->viewport()->height())
    {
        return 41;
    }
    auto* status = details->findChild<QButtonGroup*>("playStatus");
    auto* unplayed = details->findChild<QPushButton*>("unplayed");
    auto* playing = details->findChild<QPushButton*>("playing");
    auto* completed = details->findChild<QPushButton*>("completed");
    if (!status || !status->exclusive() || status->buttons().size() != 3 || !unplayed || !playing ||
        !completed || status->checkedButton() != unplayed)
    {
        return 42;
    }
    auto* page = window.findChild<QPushButton*>("gamePage");
    page->click();
    const auto checkStatus = [&](QPushButton* selected)
    {
        const auto game = std::get<atri::Game>(metadataLibrary.Show(metadataGames.front().id));
        return selected->isVisible() && status->checkedButton() == selected &&
               game.status == selected->objectName().toStdString();
    };
    playing->click();
    const auto confirm = [&](QMessageBox::StandardButton answer)
    {
        QTimer::singleShot(0, &window,
                           [answer]
                           {
                               auto* prompt = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                               prompt->button(answer)->click();
                           });
        completed->click();
    };
    confirm(QMessageBox::No);
    if (!checkStatus(playing) || completed->isChecked())
    {
        return 42;
    }
    confirm(QMessageBox::Yes);
    if (!checkStatus(completed) || playing->isChecked())
    {
        return 42;
    }
    unplayed->click();
    if (!checkStatus(unplayed))
    {
        return 42;
    }
    QList<QPushButton*> relatedButtons;
    for (auto* button : window.findChildren<QPushButton*>())
    {
        if (button->property("relatedSearch").toBool())
        {
            relatedButtons.push_back(button);
        }
    }
    if (relatedButtons.size() != 2 || relatedButtons.front()->text() != "关联作品甲")
    {
        return 31;
    }
    bool relatedSearchReady = false;
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                           auto* query = dialog ? dialog->findChild<QLineEdit*>("metadataQuery") : nullptr;
                           auto* source = dialog ? dialog->findChild<QComboBox*>("metadataSource") : nullptr;
                           auto* id = dialog ? dialog->findChild<QLineEdit*>("metadataId") : nullptr;
                           auto* link = dialog ? dialog->findChild<QPushButton*>("primary") : nullptr;
                           relatedSearchReady = query && query->text() == "关联作品甲" && source &&
                                                source->currentData() == "nextmoe" && id &&
                                                id->text().isEmpty() && link && !link->isVisible() &&
                                                dialog->findChild<QLabel*>("relatedStatus");
                           if (dialog)
                           {
                               dialog->reject();
                           }
                       });
    relatedButtons.front()->click();
    QMouseEvent back(QEvent::MouseButtonPress, QPointF(), QPointF(), Qt::BackButton, Qt::BackButton,
                     Qt::NoModifier);
    QApplication::sendEvent(page, &back);
    if (!items->isVisible())
    {
        return 43;
    }
    const auto unchangedMetadata = metadataLibrary.GetMetadata(metadataGames.front().id);
    const auto* unchanged = std::get_if<atri::Metadata>(&unchangedMetadata);
    if (!relatedSearchReady || !unchanged || unchanged->external_ids.size() != 1 ||
        unchanged->external_ids.at("nextmoe") != "12" || !unchanged->fields.contains("related") ||
        unchanged->fields.at("related").value != "关联作品甲\n关联作品乙\n关联作品甲")
    {
        return 32;
    }
#ifdef Q_OS_WIN
    auto* launchPresets = window.findChild<QComboBox*>("launchPresets");
    auto* reviewPreset = window.findChild<QPushButton*>("reviewLaunchPreset");
    if (!launchPresets || !reviewPreset || launchPresets->count() != 2 ||
        launchPresets->currentData().toString() != "direct")
    {
        return 27;
    }
    launchPresets->setCurrentIndex(launchPresets->findData(QString::fromStdString(presetId)));
    app.processEvents();
    bool reviewed = false;
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                           if (dialog && dialog->objectName() == "presetTrustReview")
                           {
                               reviewed = dialog->detailedText().contains("桌面审阅") &&
                                          dialog->detailedText().contains("visible-in-review");
                               dialog->button(QMessageBox::Cancel)->click();
                           }
                       });
    // 卡片快捷启动与详情使用同一份方案，取消审阅不能信任或运行。
    const auto point = items->visualItemRect(items->currentItem()).center();
    QMouseEvent hover(QEvent::MouseMove, point, items->viewport()->mapToGlobal(point), Qt::NoButton,
                      Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(items->viewport(), &hover);
    auto* quickPlay = items->findChild<QPushButton*>("quickPlay");
    if (!quickPlay || !quickPlay->isVisible() || quickPlay->icon().isNull() ||
        quickPlay->width() != quickPlay->height() ||
        quickPlay->height() > quickPlay->parentWidget()->height())
    {
        return 27;
    }
    const auto playPoint = quickPlay->rect().center();
    QMouseEvent down(QEvent::MouseButtonPress, playPoint, quickPlay->mapToGlobal(playPoint), Qt::LeftButton,
                     Qt::LeftButton, Qt::NoModifier);
    QMouseEvent up(QEvent::MouseButtonRelease, playPoint, quickPlay->mapToGlobal(playPoint), Qt::LeftButton,
                   Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(quickPlay, &down);
    QApplication::sendEvent(quickPlay, &up);
    if (!reviewed || std::get<atri::LaunchPresets::Json>(presets.Show(presetId)).at("trusted"))
    {
        return 27;
    }
#endif
#ifndef Q_OS_WIN
    bool reviewedDirectLaunch = false;
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           auto* dialog = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
                           reviewedDirectLaunch =
                               dialog && dialog->text().contains(QFileInfo(cli).absoluteFilePath()) &&
                               (dialog->text().contains("工作目录") ||
                                dialog->text().contains("Working directory"));
                           if (dialog)
                           {
                               dialog->button(QMessageBox::No)->click();
                           }
                       });
    play->click();
    if (!reviewedDirectLaunch)
    {
        return 29;
    }
#endif
    if (!CheckCrop(window, profile.path(), items->currentItem()->data(Qt::UserRole).toString()))
    {
        return 23;
    }
    for (auto* button : window.findChildren<QPushButton*>())
    {
        if (button->text() == "列表")
        {
            button->click();
        }
    }
    const auto settled = [&]
    {
        QDeadlineTimer limit(3000);
        while (!items->isEnabled() && !limit.hasExpired())
        {
            app.processEvents(QEventLoop::WaitForMoreEvents, 10);
        }
        return items->isEnabled();
    };
    search->setText("无匹配");
    search->setText("ｘＫ");
    if (!settled() || items->count() != 1 || title->text() != "星空")
    {
        return 17;
    }
    search->setText("无匹配");
    if (!settled() || items->count() != 0 || title->isVisible())
    {
        return 4;
    }
    search->clear();
    const auto* program = window.findChild<QComboBox*>("installations");
    if (!settled() || items->viewMode() != QListView::ListMode || !title->isVisible() ||
        !program->currentText().contains(QFileInfo(cli).fileName()))
    {
        return 5;
    }
    window.findChild<QPushButton*>("toggleNavigation")->click();
    auto* sort = window.findChild<QComboBox*>("librarySort");
    sort->setCurrentIndex(sort->findData("last_played"));
    window.findChild<QPushButton*>("sortDirection")->click();
    LibraryWindow reopened(directory);
    if (!reopened.findChild<QPushButton*>("toggleCollections")->isHidden() ||
        reopened.findChild<QComboBox*>("librarySort")->currentData() != "last_played" ||
        !reopened.findChild<QPushButton*>("sortDirection")->isChecked())
    {
        return 10;
    }
    window.findChild<QPushButton*>("toggleNavigation")->click();
    window.findChild<QPushButton*>("openStats")->click();
    auto* stats = window.findChild<QWidget*>("statisticsPage");
    auto* range = window.findChild<QComboBox*>("playRange");
    if (!stats || !range || range->currentData().toInt() != 30 || stats->findChild<QTabWidget*>())
    {
        return 60;
    }
    range->setCurrentIndex(0);
    QDeadlineTimer ready(3000);
    while (!stats->findChild<QWidget*>("yearHeatmap") && !ready.hasExpired())
    {
        app.processEvents(QEventLoop::WaitForMoreEvents, 10);
    }
    if (!stats->findChild<QWidget*>("dailyChart") || !stats->findChild<QWidget*>("yearHeatmap"))
    {
        return 61;
    }
    window.findChild<QPushButton*>("openHome")->click();
    app.processEvents();
    auto* random = window.findChild<QPushButton*>("randomGame");
    if (!random || !random->isVisible() || title->isVisible())
    {
        return 11;
    }
    random->click();
    if (!title->isVisible() || title->text() != "星空")
    {
        return 12;
    }
    const atri::Library library(directory / "atri.db");
    const auto another = library.Add("另一部作品");
    if (!std::holds_alternative<atri::Game>(another) ||
        !std::holds_alternative<atri::Metadata>(
            library.EditField(std::get<atri::Game>(another).id, "developer", "春日", 1)))
    {
        return 13;
    }
    window.findChild<QPushButton*>("openLibrary")->click();
    bool previewed = false;
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           auto* dialog = QApplication::activeModalWidget();
                           auto* installed = dialog->findChild<QComboBox*>("installed");
                           installed->setCurrentIndex(installed->findData("no"));
                           dialog->findChild<QLineEdit*>("ruleName")->setText("未安装");
                           previewed = dialog->findChild<QListWidget*>("filterPreview")->count() == 1;
                           dialog->findChild<QPushButton*>("saveRule")->click();
                       });
    window.findChild<QPushButton*>("advancedFilters")->click();
    if (!previewed || items->count() != 1 || title->text() != "另一部作品")
    {
        return 20;
    }
    LibraryWindow restored(directory);
    auto* rules = restored.findChild<QComboBox*>("smartRules");
    rules->setCurrentIndex(rules->findText("未安装"));
    rules->activated(rules->currentIndex());
    if (restored.findChild<QListWidget*>("libraryGames")->count() != 1)
    {
        return 21;
    }
    window.findChild<QPushButton*>("openLibrary")->click();
    items->selectAll();
    if (items->selectedItems().size() != 2 || title->isVisible() ||
        !window.findChild<QComboBox*>("batchAction")->isVisible())
    {
        return 14;
    }
    window.findChild<QPushButton*>("split")->click();
    sort->setCurrentIndex(sort->findData("title"));
    window.findChild<QPushButton*>("list")->click();
    if (items->selectedItems().size() != 2 || sort->currentData() != "last_played")
    {
        return 24;
    }
    window.findChild<QPushButton*>("split")->click();
    if (items->selectedItems().size() != 2 || sort->currentData() != "title")
    {
        return 25;
    }
    bool scoped = false;
    QTimer::singleShot(0, &window,
                       [&]
                       {
                           auto* panel = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                           auto* query = panel->findChild<QLineEdit*>();
                           auto* actions = panel->findChild<QListWidget*>("commands");
                           query->setText("game.launch");
                           const bool noLaunch = !actions->currentItem();
                           query->setText("ui.batch");
                           scoped = noLaunch && actions->currentItem() &&
                                    actions->currentItem()->data(Qt::UserRole) == "ui.batch";
                           panel->reject();
                       });
    window.findChild<QAction*>("commands")->trigger();
    if (!scoped || items->selectedItems().size() != 2)
    {
        return 26;
    }
    auto* developers = window.findChild<QListWidget*>("developers");
    if (developers->count() != 1)
    {
        return 15;
    }
    developers->itemActivated(developers->item(0));
    if (items->count() != 1 || title->text() != "另一部作品")
    {
        return 16;
    }
    atri::Subject detail("vndb", "v1");
    detail.fields["original"] = "Starry Sky -星の空-";
    detail.fields["english"] = "Starry Sky";
    auto match = detail;
    match.fields["name_cn"] = " 星空 ";
    if (SubjectTitles(detail, &match).join("/") != "星空/Starry Sky/Starry Sky -星の空-")
    {
        return 6;
    }
    match.external_id = "v2";
    detail.fields["name_cn"] = "\u3000";
    if (SubjectTitles(detail, &match).value(0) != "Starry Sky")
    {
        return 7;
    }
    detail.fields.erase("english");
    detail.fields["original"] = "星の空";
    if (SubjectTitles(detail).value(0) != "星の空")
    {
        return 8;
    }
    detail.fields["name_cn"] = "亚托莉 -我挚爱的时光-";
    detail.fields["original"] = "ATRI -My Dear Moments-";
    if (SubjectTitles(detail).value(0) != "ATRI -My Dear Moments-")
    {
        return 9;
    }
    window.findChild<QPushButton*>("openLibrary")->click();
    items->selectAll();
    auto* panel = window.findChild<QComboBox*>("batchAction")->parentWidget();
    bool hidden = false;
    QTimer::singleShot(50, &window,
                       [&]
                       {
                           atri::PrivacyRequest hide;
                           hide.action = "hide";
                           hide.game = std::get<atri::Game>(another).id;
                           hide.revision = 2;
                           hide.confirmed = true;
                           hidden = QApplication::activeModalWidget() &&
                                    !std::holds_alternative<atri::Error>(
                                        atri::Privacy(library.File(), hide, "test-only"));
                       });
    // 旧预览必须由隐私通知关闭。为回归失败保留有界退出时间。
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&timeout, &QTimer::timeout, &window,
                     []
                     {
                         if (auto* active = QApplication::activeModalWidget())
                         {
                             active->close();
                         }
                     });
    timeout.start(4500);
    panel->findChild<QPushButton*>("primary")->click();
    if (!hidden || !timeout.isActive())
    {
        return 18;
    }
    rules->activated(rules->currentIndex());
    if (restored.findChild<QListWidget*>("libraryGames")->count() != 0)
    {
        return 22;
    }
    return 0;
}
