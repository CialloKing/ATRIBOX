#include "oauth.hpp"
#include "async.hpp"
#include "ui.hpp"

#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkProxy>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVBoxLayout>

namespace
{
using namespace atri;
using oauth::Site;

struct Callback
{
    QString state;
    QString code;
    QString error;
};

Callback ParseCallback(const QByteArray& request, const oauth::Login& login)
{
    const auto lines = request.split('\n');
    const auto first = lines.front().trimmed().split(' ');
    if (first.size() != 3 || first[0] != "GET" || first[2] != "HTTP/1.1")
    {
        return Callback();
    }
    const QUrl redirect(QString::fromStdString(login.redirect));
    const auto expected = redirect.authority().toLatin1();
    int hosts = 0;
    for (const auto& line : lines)
    {
        if (line.left(5).toLower() == "host:")
        {
            if (line.mid(5).trimmed() != expected)
            {
                return Callback();
            }
            ++hosts;
        }
    }
    if (hosts != 1 || !first[1].startsWith(redirect.path().toLatin1() + '?'))
    {
        return Callback();
    }
    const auto target = QUrl::fromEncoded(first[1], QUrl::StrictMode);
    if (!target.isValid() || target.hasFragment())
    {
        return Callback();
    }
    const QUrlQuery query(target);
    const auto states = query.allQueryItemValues("state", QUrl::FullyDecoded);
    const auto codes = query.allQueryItemValues("code", QUrl::FullyDecoded);
    const auto errors = query.allQueryItemValues("error", QUrl::FullyDecoded);
    if (states.size() != 1 || states.front().toStdString() != login.state ||
        codes.size() + errors.size() != 1 || (codes.value(0).isEmpty() && errors.value(0).isEmpty()) ||
        codes.value(0).toUtf8().size() > 4096)
    {
        return Callback();
    }
    return Callback(states.front(), codes.value(0), errors.value(0));
}

class SignInDialog final : public QDialog
{
    const Site site_;
    const QString builtIn_;
    QLineEdit* client_ = nullptr;
    QLabel status_;
    QPushButton* start_;
    QTcpServer server_;
    QTimer timer_;
    oauth::Login login_;
    std::stop_source stop_;

    void Reset(const QString& message)
    {
        timer_.stop();
        server_.close();
        if (client_)
        {
            client_->setEnabled(true);
        }
        start_->setVisible(true);
        start_->setEnabled(!client_ || !client_->text().trimmed().isEmpty());
        status_.setText(message);
    }

    void Start()
    {
        const auto provider = oauth::Describe(site_);
        if (!server_.listen(QHostAddress::LocalHost, provider.port))
        {
            Reset(Ui("无法监听本机回调地址，请检查端口是否被占用。",
                     "Cannot listen on the callback port. Check whether it is in use.",
                     "コールバックポートが使用中か確認してください。"));
            return;
        }
        const auto id = client_ ? client_->text().trimmed() : builtIn_;
        auto result = oauth::Begin(site_, id.toStdString(), server_.serverPort());
        if (const auto* error = std::get_if<Error>(&result))
        {
            Reset(ErrorText(*error));
            return;
        }
        login_ = std::move(std::get<oauth::Login>(result));
        if (client_)
        {
            client_->setEnabled(false);
        }
        else
        {
            start_->hide();
        }
        start_->setEnabled(false);
        status_.setText(Ui("请在浏览器中完成授权，5 分钟后超时。",
                           "Finish in your browser within five minutes.",
                           "5 分以内にブラウザーで認証してください。"));
        timer_.start(300000);
        if (!QDesktopServices::openUrl(QUrl::fromEncoded(QByteArray::fromStdString(login_.url))))
        {
            Reset(
                Ui("无法打开系统浏览器。", "Could not open the browser.", "ブラウザーを開けませんでした。"));
        }
    }

    void Read(QTcpSocket& socket)
    {
        const auto bytes = socket.peek(socket.readBufferSize());
        const auto end = bytes.indexOf("\r\n\r\n");
        if (end < 0 && bytes.size() < socket.readBufferSize())
        {
            return;
        }
        // 浏览器可能预连接或请求图标。只有本次授权的唯一有效回调才能结束等待。
        const auto callback =
            end >= 0 && server_.isListening() ? ParseCallback(bytes.left(end), login_) : Callback();
        const bool valid = !callback.state.isEmpty();
        const QByteArray body =
            valid ? Ui("已收到授权响应，请返回 ATRIBOX 查看结果。", "Return to ATRIBOX to see the result.",
                       "ATRIBOX に戻って結果を確認してください。")
                  : "Invalid callback";
        QByteArray response = valid ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 400 Bad Request\r\n";
        response += "Content-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\n"
                    "Referrer-Policy: no-referrer\r\nConnection: close\r\n\r\n";
        socket.write(response + body);
        socket.disconnectFromHost();
        if (!valid)
        {
            return;
        }
        server_.close();
        timer_.stop();
        if (!callback.error.isEmpty())
        {
            Reset(callback.error == "access_denied"
                      ? Ui("已拒绝授权。", "Authorization declined.", "認証が拒否されました。")
                      : ErrorText(Error(5, "OAUTH_REJECTED", "站点拒绝授权，请检查应用配置并重新登录")));
            return;
        }
        status_.setText(Ui("正在完成登录…", "Finishing sign-in…", "ログイン中…"));
        RunAsync(
            *this,
            [login = std::move(login_), callback, stop = stop_.get_token()]
            {
                return oauth::Complete(login, callback.state.toStdString(), callback.code.toStdString(),
                                       stop);
            },
            [this](const Result<bool>& result)
            {
                if (const auto* error = std::get_if<Error>(&result))
                {
                    Reset(ErrorText(*error));
                    return;
                }
                accept();
            });
    }

    void Incoming()
    {
        while (auto* socket = server_.nextPendingConnection())
        {
            socket->setReadBufferSize(16384);
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(5000, socket, &QTcpSocket::abort);
            connect(socket, &QTcpSocket::readyRead, socket,
                    [this, socket]
                    {
                        Read(*socket);
                    });
            if (socket->bytesAvailable())
            {
                Read(*socket);
            }
        }
    }

    void AddConfiguration(QVBoxLayout& layout, const QString& client)
    {
        const auto provider = oauth::Describe(site_);
        auto* help = new QLabel(Ui(
            "使用已登记的公开 Client ID。请勿输入密钥、密码或令牌。",
            "Use a registered public Client ID. Never enter a secret, password or token.",
            "登録済みの公開 Client ID を使用します。秘密鍵やパスワード、トークンを入力しないでください。"));
        help->setWordWrap(true);
        layout.addWidget(help);
        client_ = new QLineEdit(client);
        client_->setObjectName("oauthClient");
        client_->setPlaceholderText("Client ID");
        layout.addWidget(client_);
        connect(client_, &QLineEdit::textChanged, this,
                [this](const QString& text)
                {
                    start_->setEnabled(!text.trimmed().isEmpty());
                });
        QUrl redirect("http://127.0.0.1");
        if (provider.port)
        {
            redirect.setPort(provider.port);
        }
        redirect.setPath(provider.path);
        auto* details =
            new QLabel(QString(Ui("登记回调地址\n%1\n\n只读权限与登录范围\n%2",
                                  "Registered redirect URI\n%1\n\nRead-only and sign-in scopes\n%2",
                                  "登録するコールバック URL\n%1\n\n読み取りとログインの権限\n%2"))
                           .arg(redirect.toString(), provider.scopes));
        details->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        details->setObjectName("oauthDetails");
        layout.addWidget(details);
        auto* portal = new QPushButton(Ui("查看应用配置说明 ↗", "App setup guide ↗", "アプリ設定ガイド ↗"));
        portal->setObjectName("link");
        portal->setToolTip(provider.portal);
        layout.addWidget(portal, 0, Qt::AlignLeft);
        connect(portal, &QPushButton::clicked, this,
                [this, provider]
                {
                    if (!QDesktopServices::openUrl(QUrl(provider.portal)))
                    {
                        status_.setText(provider.portal);
                    }
                });
    }

  public:
    SignInDialog(QWidget& parent, Site site, const QString& client)
        : QDialog(&parent), site_(site),
          builtIn_(site == Site::NextMoe ? ATRIBOX_NEXTMOE_CLIENT_ID : ATRIBOX_HIKARINAGI_CLIENT_ID)
    {
        setWindowTitle(site == Site::NextMoe ? "NextMoe OAuth" : "Hikarinagi OAuth");
        auto* layout = new QVBoxLayout(this);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
        start_ = buttons->addButton(Ui("打开浏览器授权", "Authorize in browser", "ブラウザーで認証"),
                                    QDialogButtonBox::AcceptRole);
        if (builtIn_.isEmpty())
        {
            AddConfiguration(*layout, client);
        }
        status_.setTextFormat(Qt::PlainText);
        status_.setWordWrap(true);
        layout->addWidget(&status_);
        start_->setObjectName("openOAuth");
        start_->setDefault(true);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, this, &SignInDialog::Start);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(&timer_, &QTimer::timeout, this,
                [this]
                {
                    Reset(Ui("登录已超时，请重试。", "Sign-in timed out. Try again.",
                             "時間切れです。再試行してください。"));
                });
        server_.setProxy(QNetworkProxy::NoProxy);
        connect(&server_, &QTcpServer::newConnection, this, &SignInDialog::Incoming);
        if (client_)
        {
            Reset(QString());
        }
        else
        {
            // 在等待窗口显示后才打开系统浏览器，让浏览器获得焦点。失败后可手动重试。
            start_->hide();
            start_->setEnabled(false);
            QTimer::singleShot(0, this, &SignInDialog::Start);
        }
        resize(450, sizeHint().height());
    }

    ~SignInDialog() override
    {
        stop_.request_stop();
    }
};
} // namespace

bool SignIn(QWidget& parent, atri::oauth::Site site, const QString& client)
{
    SignInDialog dialog(parent, site, client);
    return dialog.exec() == QDialog::Accepted;
}
