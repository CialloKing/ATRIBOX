#include "accounts.hpp"
#include "application/accounts.hpp"
#include "application/bangumi.hpp"
#include "async.hpp"
#include "oauth.hpp"
#include "sync.hpp"
#include "ui.hpp"

#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace
{
using namespace atri;
using accounts::Service;
using accounts::Source;

QLabel* Caption(const QString& text)
{
    auto* label = new QLabel(text);
    label->setObjectName("caption");
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

QVBoxLayout* PanelLayout(QFrame& frame, const QString& name, QPushButton* action)
{
    frame.setProperty("accountPanel", true);
    auto* layout = new QVBoxLayout(&frame);
    layout->setContentsMargins(16, 12, 16, 14);
    layout->setSpacing(8);
    auto* header = new QHBoxLayout;
    auto* title = new QLabel(name);
    title->setObjectName("accountTitle");
    header->addWidget(title, 1);
    header->addWidget(action);
    layout->addLayout(header);
    return layout;
}

QString TokenText(const accounts::TokenStatus& token)
{
    if (token.source == Source::Missing)
    {
        return Ui("未配置令牌", "No token", "トークン未設定");
    }
    QString source = QString::fromStdString(token.environment);
    if (token.source == Source::Local)
    {
#ifdef Q_OS_WIN
        source = Ui("Windows 凭据管理器", "Windows Credential Manager", "Windows 資格情報マネージャー");
#else
        source = Ui("仅本次运行", "This session only", "今回のみ");
#endif
    }
    return source + " · " +
           (token.valid ? Ui("已配置", "Configured", "設定済み")
                        : Ui("令牌格式有误", "Invalid token format", "形式が無効です"));
}

bool EditToken(QWidget& parent, Service service, const QString& title)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle(title);
    QVBoxLayout layout(&dialog);
    const auto token = accounts::Status(service);
#ifdef Q_OS_WIN
    const auto hint = Ui("保存到当前用户的 Windows 凭据管理器，所有档案共用。优先于环境变量 %1。",
                         "Saved in Windows Credential Manager for all your profiles. Overrides %1.",
                         "Windows 資格情報に保存し、全プロファイルで共有します。%1 より優先されます。");
#else
    const auto hint = Ui("仅在本次运行中使用，退出后清除。下次启动时可通过环境变量 %1 提供。",
                         "Used until you quit. Set %1 to provide a token on startup.",
                         "終了時に破棄します。起動時に環境変数 %1 でも指定できます。");
#endif
    auto* help = Caption(QString(hint).arg(QString::fromStdString(token.environment)));
    help->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout.addWidget(help);
    // 已保存的令牌不回填到控件，也不进入常规设置的保存流程。
    QLineEdit input;
    input.setObjectName("accessToken");
    input.setEchoMode(QLineEdit::Password);
    input.setPlaceholderText(
        service == Service::TouchGal ? "tgal_live_…" : Ui("访问令牌", "Access token", "アクセストークン"));
    if (service == Service::Vndb)
    {
        input.setPlaceholderText("xxxx-xxxxx-xxxxx-xxxx-xxxxx-xxxxx-xxxx");
    }
    layout.addWidget(&input);
    QLabel error;
    error.setWordWrap(true);
    error.setTextFormat(Qt::PlainText);
    error.hide();
    layout.addWidget(&error);
    QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    auto* save = buttons.button(QDialogButtonBox::Save);
    if (token.source == Source::Local)
    {
        save->setText(Ui("替换令牌", "Replace token", "トークンを置換"));
    }
#ifndef Q_OS_WIN
    else
    {
        save->setText(Ui("临时使用", "Use for this session", "今回のみ使用"));
    }
#endif
    save->setEnabled(false);
    layout.addWidget(&buttons);
    QObject::connect(&input, &QLineEdit::textChanged, &dialog,
                     [save](const QString& value)
                     {
                         save->setEnabled(!value.isEmpty());
                     });
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog,
                     [&]
                     {
                         auto value = input.text().trimmed().toStdString();
                         input.clear();
                         const auto result = accounts::Save(service, value);
                         std::fill(value.begin(), value.end(), '\0');
                         if (const auto* failure = std::get_if<Error>(&result))
                         {
                             error.setText(ErrorText(*failure));
                             error.show();
                             input.setFocus();
                             return;
                         }
                         dialog.accept();
                     });
    dialog.resize(420, dialog.sizeHint().height());
    return dialog.exec() == QDialog::Accepted;
}

class OAuthPanel final : public QFrame
{
    const oauth::Site site_;
    const QString name_;
    QLabel status_;
    QPushButton signIn_, check_, logout_;

    void Reload()
    {
        const auto state = oauth::SignedInClient(site_);
        const auto* id = std::get_if<std::string>(&state);
        const bool saved = id && !id->empty();
        signIn_.setText(saved ? Ui("重新登录…", "Sign in again…", "再ログイン…")
                              : Ui("浏览器登录…", "Sign in with browser…", "ブラウザーでログイン…"));
        check_.setEnabled(saved);
        logout_.setVisible(saved || !id);
        if (!id)
        {
            status_.setText(ErrorText(std::get<Error>(state)));
            return;
        }
#ifdef Q_OS_WIN
        const auto ready =
            Ui("已保存授权 · Windows 凭据管理器", "Authorization saved · Windows Credential Manager",
               "認証情報を保存済み · Windows 資格情報マネージャー");
#else
        const auto ready = Ui("已授权 · 仅本次运行", "Authorized · This session only", "認証済み · 今回のみ");
#endif
        status_.setText(saved ? ready
                              : Ui("未登录 · 仍可查询公开资料", "Signed out · Public search available",
                                   "未ログイン · 公開情報は検索可能です"));
    }

    void showEvent(QShowEvent* event) override
    {
        QFrame::showEvent(event);
        if (isEnabled())
        {
            Reload();
        }
    }

    void Check()
    {
        setEnabled(false);
        status_.setText(Ui("正在联网核对…", "Checking online…", "確認中…"));
        RunAsync(
            *this,
            [site = site_]
            {
                return oauth::Check(site);
            },
            [this](const Result<accounts::AccountInfo>& result)
            {
                setEnabled(true);
                Reload();
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status_.setText(ErrorText(*error));
                    return;
                }
                const auto& info = std::get<accounts::AccountInfo>(result);
                status_.setText(QString(Ui("已验证 · %1 (#%2)", "Verified · %1 (#%2)", "確認済み · %1 (#%2)"))
                                    .arg(QString::fromStdString(info.name), QString::fromStdString(info.id)));
            });
    }

    void Logout()
    {
        if (QMessageBox::question(
                this, name_,
                Ui("在本机所有档案中退出此账号？如需撤销应用授权，请在站点的账号设置中操作。",
                   "Sign out for all profiles on this device? To revoke access, use the site's account "
                   "settings.",
                   "この端末の全プロファイルからログアウトしますか？ 連携解除はサイトの設定から行えます。"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        {
            return;
        }
        setEnabled(false);
        RunAsync(
            *this,
            [site = site_]
            {
                return oauth::Logout(site);
            },
            [this](const Result<bool>& result)
            {
                setEnabled(true);
                Reload();
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status_.setText(ErrorText(*error));
                }
            });
    }

  public:
    OAuthPanel(oauth::Site site, const QString& name) : site_(site), name_(name)
    {
        setObjectName(oauth::Describe(site).key);
        auto* layout = PanelLayout(*this, name, &signIn_);
        layout->addWidget(
            Caption(site == oauth::Site::NextMoe
                        ? Ui("通过 NextMoe 只读查询账号、作品和批评空间评分。",
                             "Read account details, works and ErogameScape ratings via NextMoe.",
                             "NextMoe からアカウント、作品、批評空間の評価を読み取ります。")
                        : Ui("通过 Hikarinagi 开放接口只读查询账号与作品资料。",
                             "Read account and game details via the Hikarinagi API.",
                             "Hikarinagi API からアカウントと作品情報を読み取ります。")));
        status_.setWordWrap(true);
        status_.setTextFormat(Qt::PlainText);
        layout->addWidget(&status_);
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        signIn_.setObjectName("signIn");
        check_.setObjectName("checkAccount");
        check_.setText(Ui("检查账号", "Check account", "アカウントを確認"));
        logout_.setObjectName("signOut");
        logout_.setText(Ui("退出登录", "Sign out", "ログアウト"));
        actions->addWidget(&check_);
        actions->addStretch();
        actions->addWidget(&logout_);
        connect(&signIn_, &QPushButton::clicked, this,
                [this]
                {
                    const bool completed = SignIn(*this, site_);
                    Reload();
                    if (completed)
                    {
                        Check();
                    }
                });
        connect(&check_, &QPushButton::clicked, this, &OAuthPanel::Check);
        connect(&logout_, &QPushButton::clicked, this, &OAuthPanel::Logout);
    }
};

class AccountPanel final : public QFrame
{
    const Service service_;
    const std::filesystem::path file_;
    const QString name_;
    std::stop_source stop_;
    QLabel token_, account_, message_;
    QPushButton edit_, verify_, remove_, unlink_, collection_;
    bool linked_ = false;

    void Reload()
    {
        message_.hide();
        const auto token = accounts::Status(service_);
        token_.setText(TokenText(token));
        const bool local = token.source == Source::Local;
        edit_.setText(local ? Ui("替换令牌…", "Replace token…", "トークンを置換…")
                            : Ui("设置令牌…", "Set token…", "トークンを設定…"));
        remove_.setVisible(local);
        verify_.setEnabled(token.valid);
        verify_.setText(Ui("检查授权", "Check token", "認証を確認"));
        if (service_ != Service::Bangumi)
        {
            return;
        }
        const auto status = bangumi::Account(file_, "status");
        const auto* info = std::get_if<bangumi::Json>(&status);
        linked_ = info && info->at("linked").get<bool>();
        collection_.setVisible(linked_);
        unlink_.setVisible(linked_);
        if (!info)
        {
            const auto& error = std::get<Error>(status);
            account_.setText(ErrorText(error));
            // 损坏的本机授权也能离线解除，不依赖可用的令牌。
            unlink_.setVisible(error.code == "INVALID_ACCOUNT");
            verify_.setEnabled(false);
            return;
        }
        if (!linked_)
        {
            account_.setText(Ui("本档案未关联 · 公开资料查询无需登录",
                                "Not linked · Public search needs no account",
                                "未連携 · 公開情報の検索にログインは不要です"));
            verify_.setText(Ui("验证并关联账号", "Verify and link", "確認して連携"));
            return;
        }
        QStringList fields;
        for (const auto& field : info->at("write_fields"))
        {
            fields << BangumiField(field.get<std::string>());
        }
        const auto access =
            fields.isEmpty()
                ? QString(Ui("只读", "Read only", "読み取り専用"))
                : QString(Ui("可写回 %1", "Can update %1", "書き込み可 %1")).arg(fields.join(" / "));
        account_.setText(QString(Ui("本档案已关联 #%1 · %2", "Linked to #%1 · %2", "連携済み #%1 · %2"))
                             .arg(info->at("user_id").get<std::int64_t>())
                             .arg(access));
    }

    void showEvent(QShowEvent* event) override
    {
        QFrame::showEvent(event);
        if (isEnabled())
        {
            Reload();
        }
    }

    void Notify(const QString& text)
    {
        message_.setText(text);
        message_.show();
    }

    void Verify()
    {
        const bool link = service_ == Service::Bangumi && !linked_;
        if (link &&
            QMessageBox::question(
                this, name_,
                Ui("联网核对账号并关联当前档案？初次关联只允许读取游戏收藏。",
                   "Verify the account online and link this profile? New links are read-only.",
                   "アカウントを確認し、このプロファイルに連携しますか？ 初期設定は読み取り専用です。"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        {
            return;
        }
        setEnabled(false);
        Notify(Ui("正在联网核对…", "Checking online…", "確認中…"));
        RunAsync(
            *this,
            [service = service_, file = file_, link,
             stop = stop_.get_token()]() -> Result<accounts::AccountInfo>
            {
                if (service == Service::Vndb)
                {
                    return accounts::CheckVndb();
                }
                if (service == Service::TouchGal)
                {
                    const auto result = accounts::CheckTouchGal();
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        return *error;
                    }
                }
                else
                {
                    const auto result = bangumi::Account(file, link ? "link" : "check", true, stop);
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        return *error;
                    }
                }
                return accounts::AccountInfo();
            },
            [this](const Result<accounts::AccountInfo>& result)
            {
                setEnabled(true);
                Reload();
                if (const auto* error = std::get_if<Error>(&result))
                {
                    Notify(ErrorText(*error));
                    return;
                }
                const auto& info = std::get<accounts::AccountInfo>(result);
                QString text = Ui("授权检查通过", "Token verified", "認証に成功しました");
                if (service_ == Service::Vndb)
                {
                    text += " · " + QString::fromStdString(info.name + " (" + info.id + ")");
                    if (info.listRead)
                    {
                        text += " · listread";
                    }
                    if (info.listWrite)
                    {
                        text += " · listwrite";
                    }
                }
                Notify(text);
            });
    }

    void Remove()
    {
        if (QMessageBox::question(
                this, name_,
                Ui("移除本机令牌？不会撤销站点授权或解除档案关联。如有环境变量，将重新使用它。",
                   "Remove the local token? Site access and profile links are kept. An environment token "
                   "will take over if set.",
                   "端末のトークンを削除しますか？ サイトの認証と連携は残り、環境変数があれば使用します。"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
        {
            const auto result = accounts::Remove(service_);
            Reload();
            if (const auto* error = std::get_if<Error>(&result))
            {
                Notify(ErrorText(*error));
            }
        }
    }

    void Unlink()
    {
        if (QMessageBox::question(
                this, name_,
                Ui("解除本档案的关联和写回授权？保留导入内容与外部凭据。",
                   "Unlink and revoke write access? Imported records and credentials will be kept.",
                   "連携と書き込み権限を解除しますか？ 取り込んだ内容と認証情報は残ります。"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
        {
            const auto result = bangumi::Account(file_, "unlink", true);
            Reload();
            if (const auto* error = std::get_if<Error>(&result))
            {
                Notify(ErrorText(*error));
            }
        }
    }

  public:
    AccountPanel(Service service, const QString& name, const QUrl& url, const std::filesystem::path& file,
                 const std::function<void()>& refresh)
        : service_(service), file_(file), name_(name)
    {
        setObjectName(name_.toLower());
        auto* portal = new QPushButton(Ui("获取令牌 ↗", "Get token ↗", "トークンを取得 ↗"));
        portal->setObjectName("link");
        auto* layout = PanelLayout(*this, service == Service::Vndb ? "VNDB Token" : name_, portal);
        portal->setToolTip(url.toString());
        connect(portal, &QPushButton::clicked, this,
                [this, url]
                {
                    if (!QDesktopServices::openUrl(url))
                    {
                        Notify(url.toString());
                    }
                });
        account_.setObjectName("caption");
        account_.setWordWrap(true);
        account_.setTextFormat(Qt::PlainText);
        layout->addWidget(&account_);
        token_.setWordWrap(true);
        layout->addWidget(&token_);
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        edit_.setObjectName("editToken");
        verify_.setObjectName("verifyToken");
        remove_.setObjectName("removeToken");
        remove_.setText(Ui("移除令牌", "Remove token", "トークンを削除"));
        actions->addWidget(&edit_);
        actions->addWidget(&verify_);
        actions->addStretch();
        actions->addWidget(&remove_);
        connect(&edit_, &QPushButton::clicked, this,
                [this]
                {
                    if (EditToken(*this, service_, name_ + " · " + edit_.text()))
                    {
                        Reload();
                    }
                });
        connect(&remove_, &QPushButton::clicked, this, &AccountPanel::Remove);
        connect(&verify_, &QPushButton::clicked, this, &AccountPanel::Verify);
        if (service == Service::Bangumi)
        {
            auto* tools = new QHBoxLayout;
            collection_.setObjectName("bangumiCollection");
            collection_.setText(Ui("游戏收藏与权限…", "Collection and permissions…", "コレクションと権限…"));
            unlink_.setObjectName("unlinkAccount");
            unlink_.setText(Ui("解除关联", "Unlink", "連携解除"));
            tools->addWidget(&collection_);
            tools->addStretch();
            tools->addWidget(&unlink_);
            layout->addLayout(tools);
            connect(&unlink_, &QPushButton::clicked, this, &AccountPanel::Unlink);
            connect(&collection_, &QPushButton::clicked, this,
                    [this, refresh]
                    {
                        ManageBangumi(this, file_);
                        Reload();
                        refresh();
                    });
        }
        else if (service == Service::Vndb)
        {
            account_.setText(Ui("检查账号和令牌权限。公开资料查询无需登录。",
                                "Verify account and token permissions. Public search needs no sign-in.",
                                "アカウントと権限を確認します。公開情報の検索にログインは不要です。"));
        }
        else
        {
            account_.setText(Ui("搜索作品、预览详情和批量补全资料",
                                "Search, preview and fill in game metadata",
                                "作品の検索、プレビュー、作品情報の一括補完"));
        }
        message_.setTextFormat(Qt::PlainText);
        message_.setWordWrap(true);
        layout->addWidget(&message_);
    }

    ~AccountPanel() override
    {
        stop_.request_stop();
    }
};
} // namespace

QWidget* ExternalAccounts(const std::filesystem::path& file, const std::function<void()>& refresh)
{
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 12, 16, 12);
    layout->setSpacing(12);
    layout->addWidget(Caption(
        Ui("打开此页不会联网。账号更改立即生效，取消设置不会撤销账号操作。",
           "This page opens offline. Account changes apply immediately, even if you cancel settings.",
           "表示時に通信しません。アカウントの変更は即時反映され、設定をキャンセルしても元に戻りません。")));
    layout->addWidget(new AccountPanel(Service::TouchGal, "TouchGal", QUrl("https://developer.touchgal.com/"),
                                       file, refresh));
    layout->addWidget(new AccountPanel(Service::Bangumi, "Bangumi",
                                       QUrl("https://next.bgm.tv/demo/access-token"), file, refresh));
    layout->addWidget(new OAuthPanel(oauth::Site::NextMoe,
                                     Ui("鲲 Galgame 论坛", "Kun Galgame Forum", "鲲 Galgame フォーラム")));
    layout->addWidget(new OAuthPanel(oauth::Site::Hikarinagi, "Hikarinagi OAuth"));
    layout->addWidget(
        new AccountPanel(Service::Vndb, "VNDB", QUrl("https://vndb.org/u/tokens"), file, refresh));
    auto* sync = new QFrame;
    sync->setProperty("keywords", "GitHub Git WebDAV S3 SFTP SMB");
    auto* manage = new QPushButton(Ui("管理同步目标…", "Manage sync targets…", "同期先を管理…"));
    manage->setObjectName("manageTargets");
    auto* storage = PanelLayout(*sync, Ui("同步服务", "Sync services", "同期サービス"), manage);
    storage->addWidget(
        Caption(Ui("GitHub HTTPS 优先使用 GitHub CLI 登录，其他 Git 目标沿用系统 Git。WebDAV、S3 和 SFTP "
                   "按同步目标指定凭据名。",
                   "GitHub HTTPS prefers GitHub CLI. Other Git targets use system Git. WebDAV, S3 and SFTP "
                   "use a credential name per target.",
                   "GitHub HTTPS は GitHub CLI を優先します。他の Git "
                   "はシステムの認証を使用します。WebDAV、S3、SFTP は同期先ごとに資格情報名を指定します。")));
    layout->addWidget(sync);
    layout->addStretch();
    QObject::connect(manage, &QPushButton::clicked, page,
                     [page, file, refresh]
                     {
                         SyncCenter(*page, file);
                         refresh();
                     });
    return page;
}
