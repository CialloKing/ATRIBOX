#include "application/privacy.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "components/confirmation.hpp"
#include "components/widgets.hpp"
#include "library_window.hpp"
#include "task_dialog.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>

namespace
{
using namespace atri;
using Json = Sync::Json;
std::string Password(QWidget* parent, bool setting)
{
    return QInputDialog::getText(parent, brandName,
                                 setting ? Ui("输入隐私口令，首次隐藏时设置",
                                              "Enter a passphrase. First use sets it.",
                                              "パスフレーズを入力。初回に設定します")
                                         : Ui("隐私口令", "Passphrase", "パスフレーズ"),
                                 QLineEdit::Password)
        .toStdString();
}
QString Text(const Json& field)
{
    return QString::fromStdString(field.get<std::string>());
}
} // namespace

void LibraryWindow::HideGame()
{
    if (!Current())
    {
        return;
    }
    PrivacyRequest req;
    req.action = "hide";
    req.game = Current()->id;
    req.revision = Current()->revision;
    req.preview = true;
    auto password = Password(this, true);
    if (password.empty())
    {
        return;
    }
    auto result = Privacy(library_.File(), req, password);
    if (auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
        return;
    }
    const auto& records = std::get<Json>(result);
    QStringList linked;
    for (const auto& remote : records.at("remotes"))
    {
        if (remote.at("linked"))
        {
            linked << Text(remote.at("name"));
        }
    }
    if (records.at("first_use") &&
        QInputDialog::getText(this, brandName, Ui("再次输入新口令", "Repeat new passphrase", "もう一度入力"),
                              QLineEdit::Password)
                .toStdString() != password)
    {
        QMessageBox::warning(this, brandName, Ui("口令不一致", "Passphrases differ", "一致しません"));
        return;
    }
    desktop::Confirmation prompt(QMessageBox::Question, brandName,
                                 Ui("确认隐藏作品并撤销作品授权？",
                                    "Hide this game and revoke scoped grants?",
                                    "非表示にして作品の権限を取り消しますか？"),
                                 this, QMessageBox::No);
    SetRole(*prompt.button(QMessageBox::Yes), desktop::ButtonRole::Destructive);
    prompt.setInformativeText(
        QString(Ui("本机计时与备份继续。不会删除已有远端副本，请在存储端另行清理。\n已关联目标  ",
                   "Local tracking and backups continue. Remove any existing copies at the storage "
                   "provider.\nLinked targets  ",
                   "計測とバックアップは継続します。既存コピーは保存先で別途削除してください。\n連携先  ")) +
        (linked.isEmpty() ? QString("—") : linked.join(", ")));
    if (prompt.exec() != QMessageBox::Yes)
    {
        return;
    }
    req.preview = false;
    req.confirmed = true;
    result = Privacy(library_.File(), req, password);
    if (auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
    }
    ClearFilters();
    ClearArtworkCache();
    Refresh();
}

void LibraryWindow::Unlock()
{
    const auto password = Password(this, false);
    if (password.empty())
    {
        return;
    }
    TaskDialog dialog(this);
    dialog.setWindowTitle(Ui("隐私作品", "Hidden games", "非表示の作品"));
    dialog.setMinimumWidth(510);
    auto* form = new QFormLayout(&dialog);
    form->setContentsMargins(22, 22, 22, 22);
    form->setSpacing(14);
    QComboBox games, remotes, programs;
    games.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    programs.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    form->addRow(Ui("作品", "Game", "作品"), &games);
    form->addRow(Ui("同步目标", "Sync target", "同期先"), &remotes);
    form->addRow(Ui("安装实例", "Installation", "インストール先"), &programs);
    auto* row = new QHBoxLayout;
    QPushButton unhide(Ui("解除隐藏", "Unhide", "再表示")), toggle,
        sync(Ui("立即同步", "Sync now", "今すぐ同期"));
    row->addWidget(&unhide);
    row->addStretch();
    row->addWidget(&toggle);
    row->addWidget(&sync);
    form->addRow(row);
    QLabel status;
    desktop::SetupMessage(status);
    form->addRow(&status);
    Json records;
    auto selectRemote = [&]
    {
        const bool allowed = remotes.currentData().toBool();
        toggle.setText(allowed ? Ui("撤销同步", "Revoke sync", "同期を解除")
                               : Ui("允许同步", "Allow sync", "同期を許可"));
        SetRole(toggle, allowed ? desktop::ButtonRole::Destructive : desktop::ButtonRole::Normal);
        toggle.setEnabled(remotes.currentIndex() >= 0);
        sync.setEnabled(allowed && programs.currentIndex() >= 0);
    };
    auto selectGame = [&]
    {
        const auto& game = records.at(games.currentIndex());
        remotes.clear();
        programs.clear();
        for (const auto& target : game.at("remotes"))
        {
            remotes.addItem(Text(target.at("name")), target.at("allowed").get<bool>());
        }
        for (const auto& program : game.at("installations"))
        {
            programs.addItem(Text(program.at("executable")), Text(program.at("id")));
        }
        selectRemote();
    };
    auto reload = [&]
    {
        PrivacyRequest req;
        req.action = "list";
        auto result = Privacy(library_.File(), req, password);
        if (auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return false;
        }
        records = std::get<Json>(result);
        if (records.empty())
        {
            return false;
        }
        const auto previous = games.currentData();
        const auto remote = remotes.currentText();
        const QSignalBlocker block(games);
        games.clear();
        for (const auto& game : records)
        {
            games.addItem(Text(game.at("title")), Text(game.at("id")));
        }
        games.setCurrentIndex(qMax(0, games.findData(previous)));
        selectGame();
        remotes.setCurrentText(remote);
        return true;
    };
    connect(&games, &QComboBox::currentIndexChanged, &dialog, selectGame);
    connect(&remotes, &QComboBox::currentIndexChanged, &dialog, selectRemote);
    auto submit = [&](const std::string& action)
    {
        const auto message =
            action == "sync"
                ? Ui("确认同步此隐藏作品？目标将收到标题、资料标识和程序摘要等身份信息。",
                     "Sync this hidden work? The target will receive its title, external IDs and program "
                     "digest.",
                     "非表示の作品を同期しますか？作品名、外部 ID、プログラムの要約値が送信されます。")
                : Ui("确认执行所选操作？", "Confirm this action?", "実行しますか？");
        if (!desktop::Confirm(&dialog, brandName, message, desktop::ButtonRole::Primary, QMessageBox::No))
        {
            return;
        }
        PrivacyRequest req;
        req.action = action;
        req.game = games.currentData().toString().toStdString();
        req.revision = records.at(games.currentIndex()).at("revision");
        req.remote = remotes.currentText().toStdString();
        req.installation = programs.currentData().toString().toStdString();
        req.confirmed = true;
        dialog.setDisabled(true);
        status.setText(Ui("处理中…", "Working…", "処理中…"));
        RunAsync(
            dialog,
            [file = library_.File(), req, password]
            {
                return Privacy(file, req, password);
            },
            [&](const auto& result)
            {
                dialog.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status.setText(ErrorText(*error));
                }
                else
                {
                    status.setText(Ui("完成", "Done", "完了"));
                }
                if (!reload())
                {
                    dialog.accept();
                }
            });
    };
    connect(&unhide, &QPushButton::clicked, &dialog,
            [&]
            {
                submit("unhide");
            });
    connect(&toggle, &QPushButton::clicked, &dialog,
            [&]
            {
                submit(remotes.currentData().toBool() ? "deny" : "allow");
            });
    connect(&sync, &QPushButton::clicked, &dialog,
            [&]
            {
                submit("sync");
            });
    if (reload())
    {
        dialog.exec();
    }
    Refresh();
}
