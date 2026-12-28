#include "accounts.hpp"
#include "application/sessions.hpp"
#include "artwork.hpp"
#include "core/formats.hpp"
#include "library_window.hpp"
#include "components/motion.hpp"
#include "reports.hpp"
#include "sync.hpp"
#include "theme.hpp"
#include "ui.hpp"
#include <QBoxLayout>
#include <QButtonGroup>
#include <QDesktopServices>
#include <QMouseEvent>
#include <QSpinBox>
#include <QTabBar>
#include <QUrl>

#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QTabWidget>
#include <QTimer>

#ifdef Q_OS_WIN
#include "async.hpp"
#include "login.hpp"
#endif

namespace
{
// 标签与开关分列后仍允许点击文字，长名称可随窗口换行。
class OptionLabel final : public QLabel
{
  public:
    OptionLabel(const QString& text, QWidget* field) : QLabel(text)
    {
        setWordWrap(true);
        setBuddy(field);
    }

  protected:
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (auto* check = qobject_cast<QCheckBox*>(buddy());
            check && event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()))
        {
            check->click();
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }
};

class SettingsGroup final : public QWidget
{
  public:
    SettingsGroup(QWidget* page, const QString& title)
    {
        setObjectName("settingsGroup");
        setAccessibleName(title);
        auto* group = new QVBoxLayout(this);
        group->setContentsMargins(0, 0, 0, 0);
        group->setSpacing(9);
        auto* heading = new QLabel(title);
        heading->setObjectName("settingsHeading");
        group->addWidget(heading);
        auto* card = new QFrame;
        card->setObjectName("settingsCard");
        rows_ = new QVBoxLayout(card);
        rows_->setContentsMargins(18, 1, 18, 1);
        rows_->setSpacing(0);
        group->addWidget(card);
        page->layout()->addWidget(this);
    }

    QLabel* Add(const QString& label, QWidget* field, const QString& description = {})
    {
        auto* row = Row();
        auto* text = new QVBoxLayout;
        text->setSpacing(4);
        auto* title = new OptionLabel(label, field);
        text->addWidget(title);
        if (!description.isEmpty())
        {
            auto* caption = new QLabel(description);
            caption->setObjectName("caption");
            caption->setWordWrap(true);
            text->addWidget(caption);
            field->setAccessibleDescription(description);
        }
        row->addLayout(text, 1);
        if (qobject_cast<QCheckBox*>(field))
        {
            field->setProperty("settingSwitch", true);
            field->setAccessibleName(label);
        }
        else
        {
            field->setMinimumWidth(184);
            field->setMaximumWidth(238);
        }
        row->addWidget(field);
        return title;
    }

    void Add(QWidget* widget)
    {
        auto* row = Row();
        if (auto* button = qobject_cast<QPushButton*>(widget))
        {
            button->setProperty("role", "tertiary");
            row->addWidget(button, 0, Qt::AlignLeft);
        }
        else
        {
            row->addWidget(widget);
        }
    }

  private:
    QHBoxLayout* Row()
    {
        auto* row = new QFrame;
        row->setObjectName("settingRow");
        if (rows_->count())
        {
            auto* divider = new QWidget;
            divider->setObjectName("divider");
            divider->setFixedHeight(1);
            rows_->addWidget(divider);
        }
        rows_->addWidget(row);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 11, 0, 11);
        layout->setSpacing(16);
        row->setMinimumHeight(58);
        return layout;
    }

    QVBoxLayout* rows_;
};

#ifdef Q_OS_WIN
struct StartupSwitch final : QCheckBox
{
    LoginShortcut shortcut;
    QString label;
    QLabel* title = nullptr;
    bool initial = false;

    bool Changed() const
    {
        return isEnabled() && isChecked() != initial;
    }

    LoginState Refresh()
    {
        const auto state = shortcut.State();
        initial = StartsAtLogin(state);
        setChecked(initial);
        setEnabled(state == LoginState::On || state == LoginState::Off || state == LoginState::Repairable);
        QString note;
        switch (state)
        {
        case LoginState::Duplicate:
        case LoginState::AllUsers:
            note = Ui("整机安装管理", "Managed for all users", "全ユーザー共通");
            break;
        case LoginState::Disabled:
            note = Ui("已被 Windows 禁用", "Disabled by Windows", "Windows で無効");
            break;
        case LoginState::Repairable:
            note = Ui("开启可修复失效快捷方式", "Enable to repair shortcut", "有効にするとリンクを修復");
            break;
        case LoginState::Unavailable:
            note = Ui("请检查启动文件夹中的同名项", "Check the existing startup item",
                      "スタートアップの同名項目を確認");
            break;
        default:
            break;
        }
        title->setText(note.isEmpty() ? label : label + " · " + note);
        title->setEnabled(isEnabled());
        setAccessibleName(title->text());
        return state;
    }

    void showEvent(QShowEvent* event) override
    {
        // 设置页会缓存。游玩记录也可修改监听，返回时保留用户尚未保存的选择。
        if (!Changed())
        {
            Refresh();
        }
        QCheckBox::showEvent(event);
    }
};
#endif

QString OptionText(QLayoutItem* item)
{
    QStringList words;
    if (auto* layout = item->layout())
    {
        for (int i = 0; i < layout->count(); ++i)
        {
            words << OptionText(layout->itemAt(i));
        }
    }
    else if (auto* combo = qobject_cast<QComboBox*>(item->widget()))
    {
        for (int i = 0; i < combo->count(); ++i)
        {
            words << combo->itemText(i);
        }
    }
    else if (auto* widget = item->widget())
    {
        words << widget->property("text").toString();
        if (widget->layout())
        {
            words << OptionText(widget->layout());
        }
    }
    return words.join(' ');
}

bool FilterSettings(QTabWidget& tabs, const QString& term)
{
    bool found = false;
    for (int i = 0; i < tabs.count(); ++i)
    {
        auto* scroll = qobject_cast<QScrollArea*>(tabs.widget(i));
        auto* page = scroll->widget();
        const bool all = term.isEmpty() || tabs.tabText(i).contains(term, Qt::CaseInsensitive);
        bool visible = false;
        if (page->property("keywords").isValid())
        {
            visible = all || page->property("keywords").toString().contains(term, Qt::CaseInsensitive);
        }
        else if (const auto groups =
                     page->findChildren<QWidget*>("settingsGroup", Qt::FindDirectChildrenOnly);
                 !groups.isEmpty())
        {
            for (auto* group : groups)
            {
                const bool entire = all || group->accessibleName().contains(term, Qt::CaseInsensitive);
                bool any = false;
                QWidget* divider = nullptr;
                auto* rows = group->findChild<QFrame*>("settingsCard")->layout();
                for (int row = 0; row < rows->count(); ++row)
                {
                    auto* entry = rows->itemAt(row)->widget();
                    if (entry->objectName() == "divider")
                    {
                        divider = entry;
                        continue;
                    }
                    const bool match =
                        entire || OptionText(entry->layout()).contains(term, Qt::CaseInsensitive);
                    entry->setVisible(match);
                    if (divider)
                    {
                        divider->setVisible(match && any);
                    }
                    any |= match;
                }
                group->setVisible(any);
                visible |= any;
            }
        }
        else
        {
            // 账号只按公开的服务名和操作按钮查找，避开账号信息和凭据状态。
            for (auto* title : page->findChildren<QLabel*>("accountTitle"))
            {
                auto* panel = title->parentWidget();
                QStringList words{title->text(), panel->objectName(), panel->property("keywords").toString()};
                for (auto* button : panel->findChildren<QPushButton*>())
                {
                    words << button->text();
                }
                const bool match = all || words.join(' ').contains(term, Qt::CaseInsensitive);
                panel->setVisible(match);
                visible |= match;
            }
        }
        tabs.setTabVisible(i, visible);
        found |= visible;
    }
    return found;
}

QString CloseAction(const QSettings& settings)
{
    // 旧版保存任意设置都会写入 tray=false，只有启用托盘才代表用户选过关闭行为。
    const auto action =
        settings.value("closeAction", settings.value("tray").toBool() ? "tray" : "ask").toString();
    return action == "minimize" ? "tray" : action;
}

bool KeepTrayIcon(const QSettings& settings)
{
    return CloseAction(settings) == "tray" || settings.value("startInTray").toBool() ||
           settings.value("hideOnLaunch").toBool();
}

const char* TrayLabel()
{
    return Ui("最小化到系统托盘", "Minimize to system tray", "システムトレイに最小化");
}

const char* QuitLabel()
{
    return Ui("退出程序", "Quit ATRIBOX", "ATRIBOX を終了");
}

bool SaveSettings(QWidget* parent, QSettings& settings, const QString& closeAction)
{
    settings.setValue("closeAction", closeAction);
    settings.remove("tray");
    settings.sync();
    if (settings.status() == QSettings::NoError)
    {
        return true;
    }
    QMessageBox::warning(parent, brandName,
                         Ui("设置保存失败", "Could not save settings", "設定を保存できません"));
    return false;
}
} // namespace

QWidget* LibraryWindow::Preferences()
{
    struct Controls final : QWidget
    {
        QLineEdit search;
        QLabel empty;
        QButtonGroup categories;
        QTabWidget tabs;
        QSpinBox width;
        QComboBox language, metadataLanguage, theme, primary, secondary;
        QPushButton customize;
        QList<QCheckBox*> preferences;
#ifdef Q_OS_WIN
        StartupSwitch login, monitor;
#endif
        QComboBox closeAction, density;
        CustomTheme custom;
    };
    auto& dialog = *new Controls;
    dialog.setObjectName("settingsPage");
    dialog.setWindowTitle(Ui("设置", "Settings", "設定"));
    auto& layout = *new QVBoxLayout(&dialog);
    layout.setContentsMargins(24, 20, 24, 16);
    layout.setSpacing(16);
    auto* heading = new QHBoxLayout;
    auto* title = new QLabel(dialog.windowTitle());
    title->setObjectName("heading");
    heading->addWidget(title);
    heading->addStretch();
    dialog.search.setObjectName("settingsSearch");
    dialog.search.addAction(Symbol(Glyph::Search), QLineEdit::LeadingPosition);
    dialog.search.setMaximumWidth(280);
    dialog.search.setClearButtonEnabled(true);
    dialog.search.setPlaceholderText(Ui("搜索设置", "Search settings", "設定を検索"));
    dialog.search.setToolTip(
        Ui("搜索设置、选项或服务名", "Search settings, options or services", "設定・項目・サービスを検索"));
    dialog.search.setAccessibleName(dialog.search.toolTip());
    heading->addWidget(&dialog.search, 1);
    layout.addLayout(heading);
    dialog.empty.setText(Ui("没有匹配的设置", "No matching settings", "該当する設定はありません"));
    dialog.empty.hide();
    layout.addWidget(&dialog.empty, 1, Qt::AlignCenter);
    dialog.tabs.setObjectName("settingsTabs");
    auto* body = new QHBoxLayout;
    body->setSpacing(24);
    auto* navigation = new QWidget;
    navigation->setObjectName("settingsCategories");
    navigation->setAccessibleName(Ui("设置分类", "Categories", "設定項目"));
    navigation->setFixedWidth(170);
    auto* column = new QVBoxLayout(navigation);
    column->setContentsMargins(0, 0, 12, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* list = new QWidget;
    auto* categories = new QVBoxLayout(list);
    categories->setContentsMargins(0, 0, 0, 0);
    categories->setSpacing(2);
    categories->setAlignment(Qt::AlignTop);
    scroll->setWidget(list);
    column->addWidget(scroll, 1);
    body->addWidget(navigation);
    body->addWidget(&dialog.tabs, 1);
    layout.addLayout(body, 1);
    dialog.tabs.tabBar()->hide();
    connect(&dialog.categories, &QButtonGroup::idClicked, &dialog.tabs, &QTabWidget::setCurrentIndex);
    auto addPage = [&](QWidget* content, const QString& name, bool pinned = false)
    {
        auto* viewport = new QScrollArea;
        viewport->setWidgetResizable(true);
        viewport->setWidget(content);
        const int index = dialog.tabs.addTab(viewport, name);
        auto* category = new QPushButton(name);
        category->setToolTip(name);
        category->setCheckable(true);
        category->setChecked(index == dialog.tabs.currentIndex());
        dialog.categories.addButton(category, index);
        // 关于不参与分类滚动，后续添加的设置仍排在它上面。
        if (pinned)
        {
            category->setObjectName("settingsAbout");
            category->setIcon(Symbol(Glyph::Info));
            column->addWidget(category);
        }
        else
        {
            categories->addWidget(category);
        }
    };
    const auto page = [&](const QString& name, bool pinned = false)
    {
        auto* content = new QWidget;
        auto* sections = new QVBoxLayout(content);
        sections->setAlignment(Qt::AlignTop);
        sections->setContentsMargins(0, 3, 8, 8);
        sections->setSpacing(20);
        addPage(content, name, pinned);
        return content;
    };
    const auto options = [&](const QString& name)
    {
        return new SettingsGroup(page(name), name);
    };
    auto* general = page(Ui("常规", "General", "一般"));
    auto* interfaceGroup = new SettingsGroup(general, Ui("界面", "Interface", "インターフェース"));
    auto* background =
        new SettingsGroup(general, Ui("启动与后台", "Startup and background", "起動とバックグラウンド"));
    auto* closing = new SettingsGroup(general, Ui("关闭窗口", "Closing the window", "ウィンドウを閉じる"));
    const auto openSync = [this]
    {
        OpenSync();
    };
    addPage(ExternalAccounts(
                library_.File(),
                [this]
                {
                    Refresh();
                },
                openSync),
            Ui("外部账号", "External accounts", "外部アカウント"));
    auto* appearance = options(Ui("外观与标题", "Appearance", "外観とタイトル"));
    auto* home = options(Ui("首页", "Home", "ホーム"));
    auto* library = options(Ui("游戏库", "Library", "ライブラリ"));
    auto* launch = options(Ui("游戏启动", "Launch", "ゲーム起動"));
    auto* metadata = options(Ui("作品资料", "Metadata", "作品情報"));
    auto* profile = options(Ui("档案与隐私", "Profile and privacy", "プライバシー"));
    auto* sync = options(Ui("同步与备份", "Sync and backup", "同期とバックアップ"));
    addPage(StoragePage(library_), Ui("存储管理", "Storage", "ストレージ管理"));
    auto* advanced = options(Ui("高级", "Advanced", "詳細"));
    const auto aboutTitle = Ui("关于", "About", "アプリについて");
    auto* about = new SettingsGroup(page(aboutTitle, true), aboutTitle);
    connect(&dialog.tabs, &QTabWidget::currentChanged, &dialog.categories,
            [&dialog](int index)
            {
                if (auto* button = dialog.categories.button(index))
                {
                    button->setChecked(true);
                }
            });
    auto help = [](SettingsGroup* group, const QString& text)
    {
        auto* label = new QLabel(text);
        label->setObjectName("caption");
        label->setWordWrap(true);
        label->setTextFormat(Qt::PlainText);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        group->Add(label);
    };
    const auto link = [&dialog](SettingsGroup* group, const char* label, auto callback)
    {
        auto* button = new QPushButton(label);
        group->Add(button);
        connect(button, &QPushButton::clicked, &dialog, callback);
        return button;
    };
    dialog.width.setRange(176, 256);
    dialog.width.setValue(settings_.value("navigation/width", 184).toInt());
    dialog.width.setSuffix(" px");
    appearance->Add(Ui("侧栏宽度", "Sidebar width", "サイドバーの幅"), &dialog.width);
    link(library, Ui("扫描与导入…", "Scan and import…", "スキャンと登録…"),
         [this]
         {
             Scan({});
         });
    link(library, Ui("导入 Steam…", "Import Steam…", "Steam から追加…"),
         [this]
         {
             Scan({}, true);
         });
    link(metadata, Ui("补全全部可见作品资料…", "Fill visible games…", "表示作品の情報補完…"),
         [this]
         {
             FillMetadata(false);
         });
    link(sync, Ui("同步中心与同步范围", "Sync center and scope", "同期センターと範囲"), openSync);
    help(sync, Ui("代理沿用系统或 HTTPS_PROXY、ALL_PROXY 与 NO_PROXY 的设置。",
                  "Proxy settings follow the system or HTTPS_PROXY, ALL_PROXY and NO_PROXY.",
                  "プロキシはシステムまたは HTTPS_PROXY、ALL_PROXY、NO_PROXY の設定に従います。"));
#ifdef Q_OS_WIN
    help(launch, Ui("启动方案、参数、转区工具和辅助程序按安装实例保存。可在作品主页的启动菜单中新建参数方案并"
                    "审阅，复杂方案使用 "
                    "preset import 导入。",
                    "Arguments, locale tools and helpers belong to the installation. Review launch presets "
                    "or add arguments on the game page. Use preset import for advanced settings.",
                    "引数、ロケール変換や補助ツールはインストール先ごとに設定します。作品ページで引数を追加で"
                    "きます。詳細設定は pres"
                    "et import で追加できます。"));
#else
    help(launch,
         Ui("本机程序启动前会显示程序与工作目录。", "Check the program and working directory before launch.",
            "起動前にプログラムと作業ディレクトリを確認します。"));
#endif
    link(launch, Ui("在游戏库选择作品", "Choose a game in the library", "ライブラリで作品を選ぶ"),
         [this]
         {
             Navigate(Page::Library);
         });
    link(advanced, Ui("清空图片内存缓存", "Clear image memory cache", "画像メモリキャッシュを消去"),
         [this]
         {
             ClearArtworkCache();
             Notify(*this, Ui("已清空图片缓存", "Image cache cleared", "画像キャッシュを消去しました"));
         })
        ->setProperty("role", "destructive");
    help(advanced, QString(Ui("Agent API v%1 · MCP 与授权由本机 CLI 管理。",
                              "Agent API v%1 · Manage MCP and access through the local CLI.",
                              "Agent API v%1 · MCP と権限はローカル CLI で管理します。"))
                       .arg(atri::agent_api_version));
    help(about, QString("ATRIBOX " ATRIBOX_VERSION "    ·    Qt %1    ·    GPL v3").arg(qVersion()));
    help(about,
         QString(Ui("数据库 %1    快照 %2    同步协议 %3", "Database %1    Snapshot %2    Sync protocol %3",
                    "データベース %1    スナップショット %2    同期プロトコル %3"))
             .arg(atri::database_schema_version)
             .arg(atri::snapshot_schema_version)
             .arg(atri::sync_protocol_version));
    link(about, Ui("查看版本更新…", "View releases…", "更新を確認…"),
         []
         {
             QDesktopServices::openUrl(QUrl("https://github.com/CialloKing/ATRIBOX/releases"));
         });
    link(about, Ui("查看许可证…", "License…", "ライセンス…"),
         []
         {
             QDesktopServices::openUrl(QUrl("https://github.com/CialloKing/ATRIBOX/blob/main/LICENSE"));
         });
    dialog.language.addItems(QStringList() << "简体中文" << "English" << "日本語");
    dialog.language.setCurrentIndex(uiLanguage);
    dialog.metadataLanguage.setObjectName("metadataLanguage");
    dialog.metadataLanguage.addItem(Ui("来源默认", "Provider default", "取得元の既定値"), "");
    dialog.metadataLanguage.addItem("简体中文", "zh-Hans");
    dialog.metadataLanguage.addItem("English", "en");
    dialog.metadataLanguage.addItem("日本語", "ja");
    dialog.metadataLanguage.setCurrentIndex(
        qMax(0, dialog.metadataLanguage.findData(settings_.value("metadataLanguage"))));
    dialog.metadataLanguage.setToolTip(
        Ui("用于后续资料查询。来源不支持时保留可用资料。",
           "Applies to future lookups. Providers may return another language.",
           "次回の検索から適用します。対応していない場合は取得できる情報を使います。"));
    dialog.theme.addItems(QStringList()
                          << Ui("浅色", "Light", "ライト") << Ui("深色", "Dark", "ダーク")
                          << Ui("跟随系统", "System", "システム") << Ui("自定义", "Custom", "カスタム"));
    const int mode = settings_.value("theme", 0).toInt();
    dialog.theme.setCurrentIndex(mode >= 0 && mode < dialog.theme.count() ? mode : 0);
    dialog.custom = CustomTheme::Decode(settings_.value("customTheme").toByteArray()).value_or(CustomTheme());
    dialog.primary.addItem(Ui("登记标题", "Library title", "登録タイトル"), "");
    dialog.secondary.addItem(Ui("不显示", "Off", "表示しない"), "");
    dialog.secondary.addItem(Ui("登记标题", "Library title", "登録タイトル"), "title");
    auto titles = [&](QComboBox& box, const char* key)
    {
        box.addItem(Ui("原文", "Original", "原題"), "original");
        box.addItem("简体中文", "name_cn");
        box.addItem("English", "english");
        box.setCurrentIndex(qMax(0, box.findData(settings_.value(key, ""))));
        box.setObjectName(key);
    };
    titles(dialog.primary, "primary");
    titles(dialog.secondary, "secondary");
    dialog.language.setObjectName("language");
    dialog.theme.setObjectName("theme");
    interfaceGroup->Add(Ui("界面语言 / Language", "Interface language", "表示言語 / Language"),
                        &dialog.language);
    appearance->Add(Ui("主标题", "Title", "メインタイトル"), &dialog.primary);
    appearance->Add(Ui("副标题", "Subtitle", "サブタイトル"), &dialog.secondary);
    metadata->Add(Ui("资料语言", "Metadata language", "作品情報の言語"), &dialog.metadataLanguage);
    auto* themeOptions = new QWidget;
    auto* themes = new QHBoxLayout(themeOptions);
    themes->setContentsMargins(0, 0, 0, 0);
    themes->addWidget(&dialog.theme, 1);
    dialog.customize.setText(Ui("调色…", "Colors…", "配色…"));
    dialog.customize.setObjectName("themeEditor");
    themes->addWidget(&dialog.customize);
    appearance->Add(Ui("主题", "Theme", "テーマ"), themeOptions)->setBuddy(&dialog.theme);
    connect(&dialog.customize, &QPushButton::clicked, &dialog,
            [this, &dialog]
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
                if (EditTheme(dialog, dialog.custom, cover))
                {
                    dialog.theme.setCurrentIndex(3);
                }
            });
    auto option = [&](SettingsGroup* group, const char* key, const char* label, bool initial = false)
    {
        auto* check = new QCheckBox;
        check->setObjectName(key);
        check->setChecked(settings_.value(key, initial).toBool());
        connect(check, &QCheckBox::toggled, check,
                [check](bool checked)
                {
                    const auto current = check->property("switchPosition");
                    motion::Animate(*check, 150, current.isValid() ? current.toDouble() : !checked, checked,
                                    [check](double position)
                                    {
                                        check->setProperty("switchPosition", position);
                                        check->update();
                                    });
                });
        group->Add(label, check);
        dialog.preferences.append(check);
        return check;
    };
    dialog.density.addItems(
        {Ui("极简", "Minimal", "シンプル"), Ui("标准", "Standard", "標準"), Ui("详细", "Detailed", "詳細")});
    dialog.density.setCurrentIndex(qBound(0, settings_.value("cards/density", 1).toInt(), 2));
    appearance->Add(Ui("封面墙信息", "Card details", "表紙の情報量"), &dialog.density);
    option(appearance, "cards/pin", Ui("收藏置顶", "Pin favorites first", "お気に入りを先頭に表示"));
    option(profile, "blurAll", Ui("模糊所有作品封面", "Blur all game covers", "すべての表紙をぼかす"));
    option(home, "home/stats", Ui("统计卡片", "Summary cards", "統計カード"), true);
    option(home, "home/added", Ui("最近添加", "Recently added", "最近追加"), true);
    option(home, "home/activity",
           Ui("宽屏最近活动", "Activity on wide screens", "ワイド画面のアクティビティ"), true);
    option(home, "home/random", Ui("随机推荐", "Discover", "おすすめ"), true);
    option(home, "home/favorites", Ui("收藏作品", "Favorites", "お気に入り"), true);
    option(home, "home/background", Ui("继续游玩背景", "Continue playing background", "プレイ再開の背景"),
           true);
    auto* effects =
        option(appearance, "animation", Ui("界面动效", "Interface animations", "画面アニメーション"), true);
    auto* performance =
        option(appearance, "performance",
               Ui("性能模式 · 停用动效并缩减缓存", "Performance mode · less cache, no effects",
                  "省負荷モード・キャッシュ削減と効果の無効化"));
    effects->setDisabled(performance->isChecked());
    connect(performance, &QCheckBox::toggled, effects, &QCheckBox::setDisabled);
#ifdef Q_OS_WIN
    option(launch, "autoSaveMonitor",
           Ui("未设置存档位置时，启动游戏自动申请管理员权限监控存档",
              "Ask for admin access to find saves on launch when no rules are set",
              "保存先が未設定なら、ゲーム起動時に管理者権限を求めてセーブを監視"),
           true)
        ->setToolTip(
            Ui("跳过 Steam 安装。仅为 atribox-monitor.exe "
               "申请权限。拒绝授权仍会启动游戏。关闭此项会停止自动监控。",
               "Steam installations are skipped. Only atribox-monitor.exe requests elevation. Declining "
               "still starts the game. Turning this off stops automatic monitoring.",
               "Steam 版は対象外です。管理者権限は atribox-monitor.exe "
               "のみが要求します。拒否してもゲームは起動します。無効にすると自動監視は終了します。"));
    option(profile, "capture",
           Ui("Ctrl+Alt+F9 截取前台游戏窗口", "Ctrl+Alt+F9 captures the foreground game",
              "Ctrl+Alt+F9 で手前のゲームを撮影"));
    option(profile, "spoiler",
           Ui("新截图默认标记为剧透", "Mark new screenshots as spoilers", "新しい画像をネタバレにする"));
    const auto startup = [&](StartupSwitch& item, const char* key, const char* label,
                             const LoginShortcut& shortcut, const QString& description = {})
    {
        item.setObjectName(key);
        item.label = label;
        item.shortcut = shortcut;
        item.title = background->Add(label, &item, description);
        if (item.Refresh() == LoginState::Duplicate)
        {
            auto* remove = new QPushButton(
                Ui("移除重复的个人启动项", "Remove duplicate user shortcut", "重複した個人用リンクを削除"));
            background->Add(remove);
            connect(remove, &QPushButton::clicked, &item,
                    [this, &item, remove]
                    {
                        if (!item.shortcut.RemoveDuplicate())
                        {
                            QMessageBox::warning(
                                this, brandName,
                                Ui("启动项清理失败", "Could not remove shortcut", "リンクを削除できません"));
                        }
                        remove->setEnabled(item.Refresh() == LoginState::Duplicate);
                    });
        }
        connect(qApp, &QApplication::applicationStateChanged, &item,
                [&item](Qt::ApplicationState state)
                {
                    if (state == Qt::ApplicationActive && !item.Changed())
                    {
                        item.Refresh();
                    }
                });
    };
    startup(dialog.login, "login",
            Ui("登录 Windows 时启动", "Start when I sign in to Windows", "Windows ログオン時に起動"),
            LoginShortcut::ForProfile(directory_));
#endif
    option(background, "startInTray", Ui("启动时进入托盘", "Start in tray", "トレイで起動"));
#ifdef Q_OS_WIN
    startup(
        dialog.monitor, "persistentMonitor", Ui("持续监听", "Continuous monitoring", "常時監視"),
        LoginShortcut::ForProfile(directory_, LoginTarget::Monitor),
        Ui("开启后立即监听游戏，登录 Windows 时自动恢复。无需打开主窗口。",
           "Start tracking games now and resume at Windows sign-in, even with the desktop app closed.",
           "すぐにゲームの監視を開始し、Windows ログオン時に自動再開します。画面を開く必要はありません。"));
    link(background,
         Ui("管理 Windows 启动应用 ↗", "Manage Windows startup apps ↗", "Windows のスタートアップ設定 ↗"),
         []
         {
             QDesktopServices::openUrl(QUrl("ms-settings:startupapps"));
         });
#endif
    dialog.closeAction.setObjectName("closeAction");
    dialog.closeAction.addItem(Ui("每次询问", "Ask every time", "毎回確認する"), "ask");
    dialog.closeAction.addItem(TrayLabel(), "tray");
    dialog.closeAction.addItem(QuitLabel(), "quit");
    dialog.closeAction.setCurrentIndex(qMax(0, dialog.closeAction.findData(CloseAction(settings_))));
    closing->Add(Ui("点击关闭按钮时", "When closing the window", "ウィンドウを閉じるとき"),
                 &dialog.closeAction);
#ifdef Q_OS_WIN
    option(launch, "hideOnLaunch",
           Ui("启动游戏时隐藏，结束后恢复", "Hide during play and restore on exit",
              "プレイ中に隠し、終了後に再表示"));
#endif
    auto* privacy = new QPushButton(Ui("解锁隐私作品…", "Unlock hidden games…", "非表示の作品を開く…"));
    privacy->setObjectName("unlock");
    profile->Add(privacy);
    auto* imports =
        new QPushButton(Ui("从同步目标导入作品…", "Import from sync target…", "同期先から作品を追加…"));
    sync->Add(imports);
    connect(imports, &QPushButton::clicked, &dialog,
            [this, &dialog]
            {
                ManageSync(dialog, library_.File(), "", "");
                Refresh();
            });
    auto* devices = new QPushButton(Ui("便携档案与设备…", "Profile devices…", "プロファイルと端末…"));
    devices->setObjectName("manageDevices");
    advanced->Add(devices);
    connect(devices, &QPushButton::clicked, &dialog,
            [this, &dialog]
            {
                if (ChooseDevice(&dialog, library_.File()))
                {
                    Refresh();
                }
            });
    auto* backups =
        new QPushButton(Ui("数据库备份与恢复…", "Database backups…", "データベースのバックアップ…"));
    sync->Add(backups);
    connect(backups, &QPushButton::clicked, &dialog,
            [this, &dialog]
            {
                ManageBackups(&dialog, library_.File());
            });
    connect(privacy, &QPushButton::clicked, &dialog,
            [this]
            {
                Unlock();
            });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    buttons->setObjectName("settingsFooter");
    buttons->setLayoutDirection(Qt::RightToLeft);
    buttons->button(QDialogButtonBox::Save)->setText(Ui("保存", "Save", "保存"));
    buttons->button(QDialogButtonBox::Cancel)->setText(Ui("取消", "Cancel", "キャンセル"));
    // 高缩放时只滚动选项，保留底部保存和取消按钮。
    auto* rule = new QWidget;
    rule->setObjectName("divider");
    rule->setFixedHeight(1);
    layout.addWidget(rule);
    layout.addWidget(buttons, 0, Qt::AlignRight | Qt::AlignAbsolute);
    connect(&dialog.search, &QLineEdit::textChanged, &dialog,
            [&dialog, navigation](const QString& text)
            {
                const bool found = FilterSettings(dialog.tabs, text.trimmed());
                dialog.tabs.tabBar()->hide();
                int first = -1;
                for (int i = 0; i < dialog.tabs.count(); ++i)
                {
                    const bool visible = dialog.tabs.isTabVisible(i);
                    dialog.categories.button(i)->setVisible(visible);
                    if (visible && first < 0)
                    {
                        first = i;
                    }
                    if (visible)
                    {
                        static_cast<QScrollArea*>(dialog.tabs.widget(i))->verticalScrollBar()->setValue(0);
                    }
                }
                if (first >= 0 && !text.trimmed().isEmpty())
                {
                    dialog.tabs.setCurrentIndex(first);
                }
                navigation->setVisible(found);
                dialog.tabs.setVisible(found);
                dialog.empty.setVisible(!found);
            });
    // 在搜索框按回车进入结果，不能触发默认的保存按钮。
    for (auto key : {Qt::Key_Return, Qt::Key_Enter})
    {
        auto* enter = new QShortcut(QKeySequence(key), &dialog.search);
        enter->setContext(Qt::WidgetShortcut);
        connect(enter, &QShortcut::activated, &dialog.tabs,
                [&dialog]
                {
                    if (auto* button = dialog.categories.checkedButton(); button && button->isVisible())
                    {
                        button->setFocus(Qt::ShortcutFocusReason);
                    }
                });
    }
    connect(buttons, &QDialogButtonBox::rejected, &dialog,
            [this]
            {
                ForgetPage(Page::Settings);
                Back();
            });
    connect(buttons, &QDialogButtonBox::accepted, &dialog,
            [this, &dialog]
            {
                if (SyncBusy())
                {
                    Notify(*this, Ui("请在同步完成后保存", "Save after synchronization finishes",
                                     "同期終了後に保存してください"));
                    return;
                }
                settings_.setValue("navigation/width", dialog.width.value());
                settings_.setValue("cards/density", dialog.density.currentIndex());
                ClearArtworkCache();
                settings_.setValue("language", dialog.language.currentIndex());
                settings_.setValue("metadataLanguage", dialog.metadataLanguage.currentData());
                settings_.setValue("theme", dialog.theme.currentIndex());
                settings_.setValue("customTheme", dialog.custom.Encode());
                settings_.setValue("primary", dialog.primary.currentData());
                settings_.setValue("secondary", dialog.secondary.currentData());
                // 只保存本档案的选项。登录启动和外部账号各自管理。
                for (auto* check : dialog.preferences)
                {
                    settings_.setValue(check->objectName(), check->isChecked());
                }
                const auto finish = [this](bool saved)
                {
                    Rebuild();
                    if (saved)
                    {
                        Notify(*this, Ui("设置已保存", "Settings saved", "設定を保存しました"));
                    }
                };
                const bool saved = SaveSettings(this, settings_, dialog.closeAction.currentData().toString());
#ifdef Q_OS_WIN
                bool loginSaved = true;
                if (saved && dialog.login.Changed() &&
                    !dialog.login.shortcut.SetEnabled(dialog.login.isChecked()))
                {
                    loginSaved = false;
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
                if (saved && dialog.monitor.Changed())
                {
                    const auto action = dialog.monitor.isChecked() ? atri::WorkerAction::Start
                                                                   : atri::WorkerAction::UntilIdle;
                    dialog.setEnabled(false);
                    RunAsync(
                        dialog,
                        [file = library_.File(), shortcut = dialog.monitor.shortcut, action]
                        {
                            return ChangeMonitoring(file, shortcut, action);
                        },
                        [this, finish, loginSaved](const atri::Result<atri::WorkerStatus>& result)
                        {
                            const auto* error = std::get_if<atri::Error>(&result);
                            if (error)
                            {
                                QMessageBox::warning(this, brandName, ErrorText(*error));
                            }
                            finish(!error && loginSaved);
                        });
                    return;
                }
                finish(saved && loginSaved);
#else
                finish(saved);
#endif
            });
    return &dialog;
}

void LibraryWindow::UpdateTray()
{
    tray_.hide();
    auto* old = tray_.contextMenu();
    tray_.setContextMenu(nullptr);
    delete old;
    auto showWindow = [this]
    {
        setWindowState(windowState() & ~Qt::WindowMinimized);
        show();
        raise();
        activateWindow();
        // 仅本次选择托盘时，恢复窗口后不再保留临时图标。
        if (!KeepTrayIcon(settings_))
        {
            tray_.hide();
        }
    };
    auto* menu = new QMenu(this);
    auto* open = menu->addAction(Ui("打开 ATRIBOX", "Open ATRIBOX", "ATRIBOX を開く"), this,
                                 [this, showWindow]
                                 {
                                     Refresh();
                                     showWindow();
                                 });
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
            [this, resume, showWindow]
            {
                const auto id = resume->data().toString().toStdString();
                if (!id.empty() && !QApplication::activeModalWidget())
                {
                    showWindow();
                    ResumeGame(id);
                }
            });
#endif
    menu->addAction(Ui("退出", "Quit", "終了"), this,
                    [this]
                    {
                        // 托盘菜单已明确要求退出，跳过主窗口关闭按钮的询问和最小化逻辑。
                        if (!SyncBusy())
                        {
                            tray_.hide();
                            QCoreApplication::exit();
                        }
                    });
    tray_.setIcon(BrandIcon());
    tray_.setToolTip(brandName);
    tray_.setContextMenu(menu);
    connect(&tray_, &QSystemTrayIcon::activated, open,
            [open](QSystemTrayIcon::ActivationReason reason)
            {
                if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
                {
                    open->trigger();
                }
            });
    if (KeepTrayIcon(settings_) && QSystemTrayIcon::isSystemTrayAvailable())
    {
        tray_.show();
    }
}

void LibraryWindow::closeEvent(QCloseEvent* event)
{
    if (qApp->isSavingSession())
    {
        QWidget::closeEvent(event);
        return;
    }
    if (SyncBusy())
    {
        Notify(*this, Ui("同步仍在进行", "Synchronization in progress", "同期中です"));
        event->ignore();
        return;
    }
    auto action = CloseAction(settings_);
    if (action != "tray" && action != "quit")
    {
        QMessageBox prompt(QMessageBox::Question, brandName,
                           Ui("关闭窗口时要怎么做？", "What should ATRIBOX do when you close the window?",
                              "ウィンドウを閉じるときの動作を選んでください。"),
                           QMessageBox::NoButton, this);
        prompt.setInformativeText(Ui("可在“设置 → 常规”中修改。",
                                     "You can change this in Settings → General.",
                                     "「設定 → 一般」で変更できます。"));
        auto* remember = new QCheckBox(Ui("记住我的选择", "Remember my choice", "選択を記憶する"));
        remember->setChecked(!settings_.contains("closeAction"));
        prompt.setCheckBox(remember);
        auto* tray = prompt.addButton(TrayLabel(), QMessageBox::AcceptRole);
        auto* quit = prompt.addButton(QuitLabel(), QMessageBox::DestructiveRole);
        auto* cancel = prompt.addButton(Ui("取消", "Cancel", "キャンセル"), QMessageBox::RejectRole);
        prompt.setDefaultButton(tray);
        prompt.setEscapeButton(cancel);
        prompt.exec();
        if (prompt.clickedButton() != tray && prompt.clickedButton() != quit)
        {
            event->ignore();
            return;
        }
        action = prompt.clickedButton() == tray ? "tray" : "quit";
        if (remember->isChecked())
        {
            SaveSettings(this, settings_, action);
        }
    }
    if (action == "quit")
    {
        QWidget::closeEvent(event);
        return;
    }
    event->ignore();
    if (QSystemTrayIcon::isSystemTrayAvailable())
    {
        // 首次询问或只对本次生效时，启动阶段还没有显示托盘图标。
        tray_.show();
        hide();
        ClearArtworkCache();
        return;
    }
    // 托盘不可用时也要保留可恢复的窗口。
    showMinimized();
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
    ClearArtworkCache();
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
