#include "application/bangumi.hpp"
#include "async.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace
{
using namespace atri;
using Json = bangumi::Json;

QString Text(const Json& value)
{
    return QString::fromStdString(value.get_ref<const std::string&>());
}

QString Field(const std::string& field)
{
    if (field == "status")
    {
        return Ui("状态", "Status", "状態");
    }
    if (field == "rating")
    {
        return Ui("评分", "Rating", "評価");
    }
    return field == "comment" ? Ui("短评", "Comment", "短評") : Ui("个人标签", "Tags", "個人タグ");
}

QString Value(const std::string& field, const Json& value)
{
    if (field == "status")
    {
        return StatusFor(Text(value)).name;
    }
    if (field == "rating")
    {
        return value == 0 ? Ui("未评分", "Unrated", "未評価") : QString::number(value.get<int>());
    }
    if (field == "tags")
    {
        QStringList tags;
        for (const auto& tag : value)
        {
            tags << Text(tag);
        }
        return tags.join(" · ");
    }
    return Text(value);
}

QString Direction(const Json& value)
{
    if (value == "equal")
    {
        return Ui("相同", "Equal", "一致");
    }
    if (value == "conflict")
    {
        return Ui("冲突", "Conflict", "競合");
    }
    return value == "download" ? Ui("可导入", "Download", "取込")
                               : Ui("本机修改", "Local change", "ローカル変更");
}

bool Confirm(QWidget* parent, const QString& title, const QString& details)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.resize(640, 380);
    QVBoxLayout layout(&dialog);
    QPlainTextEdit review(details);
    review.setReadOnly(true);
    layout.addWidget(&review);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout.addWidget(&buttons);
    // 对话框显示时 Qt 可能把默认操作切到第一个取得焦点的按钮。
    buttons.button(QDialogButtonBox::Ok)->setAutoDefault(false);
    buttons.button(QDialogButtonBox::Cancel)->setDefault(true);
    buttons.button(QDialogButtonBox::Cancel)->setFocus();
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    return dialog.exec() == QDialog::Accepted;
}

class CollectionDialog final : public QDialog
{
    std::filesystem::path file_;
    std::int64_t user_ = 0;
    std::string plan_;
    std::set<std::string> failed_;
    std::stop_source stop_;
    bool busy_ = false;
    // 成员控件由 C++ 依次析构，父页面必须比所有子控件活得更久。
    QWidget page_;
    QPushButton save_{Ui("保存权限", "Save permissions", "権限を保存")};
    QLabel account_, status_;
    QPushButton link_{Ui("关联账号", "Link account", "連携")};
    QPushButton check_{Ui("检查授权", "Check token", "認証を確認")};
    QPushButton unlink_{Ui("解除关联", "Unlink", "連携解除")};
    QPushButton preview_{Ui("联网预览", "Preview online", "取得して確認")};
    QPushButton retry_{Ui("复查失败项", "Review failures", "失敗分を再確認")};
    QPushButton apply_{Ui("核对所选更改…", "Review changes…", "変更を確認…")};
    QPushButton close_{Ui("关闭", "Close", "閉じる")};
    QLineEdit search_;
    QTreeWidget tree_;
    QPlainTextEdit detail_;
    std::map<std::string, QCheckBox*> grants_;

    void Clear()
    {
        tree_.clear();
        detail_.clear();
        plan_.clear();
        apply_.setEnabled(false);
    }

    void AccountView(const Json& info)
    {
        Clear();
        failed_.clear();
        retry_.hide();
        user_ = info.value("user_id", std::int64_t(0));
        save_.setEnabled(false);
        link_.setVisible(!user_);
        check_.setVisible(user_ != 0);
        unlink_.setVisible(user_ != 0);
        preview_.setEnabled(user_ != 0);
        const auto allowed = info.at("write_fields").get<std::set<std::string>>();
        for (const auto& [key, box] : grants_)
        {
            box->setEnabled(user_ != 0);
            box->setChecked(allowed.contains(key));
        }
        account_.setText(user_ ? QString("Bangumi  ·  %1").arg(user_) : Ui("未关联", "Not linked", "未連携"));
        status_.setText(info.at("verified").get<bool>()
                            ? Ui("账号已核实", "Account verified", "認証済み")
                            : Ui("关联和授权保存在本档案。预览只读取游戏收藏。",
                                 "Link and permissions are local to this profile. Preview is read-only.",
                                 "連携と権限はこのプロファイル専用です。プレビューは読み取りのみです。"));
    }

    void ShowAccount(const Result<Json>& result)
    {
        if (const auto* error = std::get_if<Error>(&result))
        {
            status_.setText(ErrorText(*error));
            return;
        }
        AccountView(std::get<Json>(result));
    }

    void Authorize()
    {
        if (!user_)
        {
            return;
        }
        std::vector<std::string> fields;
        QStringList names;
        for (const auto& [key, box] : grants_)
        {
            if (box->isChecked())
            {
                fields.push_back(key);
                names << Field(key);
            }
        }
        const auto message =
            names.empty()
                ? QString(Ui("撤销本档案的全部写回权限？", "Revoke all write permissions?",
                             "すべての書き込み権限を取り消しますか？"))
                : QString(Ui("只允许写回以下字段，每次仍需确认。\n%1",
                             "Allow these fields only? Each update still requires confirmation.\n%1",
                             "次の項目のみ書き込みを許可しますか？ 毎回確認が必要です。\n%1"))
                      .arg(names.join(" · "));
        if (QMessageBox::question(this, account_.text(), message, QMessageBox::Yes | QMessageBox::Cancel,
                                  QMessageBox::Cancel) == QMessageBox::Yes)
        {
            ShowAccount(bangumi::Authorize(file_, user_, fields, true));
        }
    }

    template <class Work, class Done> void Run(Work work, Done done)
    {
        busy_ = true;
        page_.setEnabled(false);
        close_.setText(Ui("停止", "Stop", "停止"));
        stop_ = std::stop_source();
        status_.setText(Ui("正在核对账号与收藏…", "Checking account and collection…",
                           "アカウントとコレクションを確認中…"));
        RunAsync(
            *this,
            [work, stop = stop_.get_token()]
            {
                return work(stop);
            },
            [this, done](Result<Json> result)
            {
                busy_ = false;
                page_.setEnabled(true);
                close_.setText(Ui("关闭", "Close", "閉じる"));
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status_.setText(ErrorText(*error));
                    return;
                }
                done(std::get<Json>(std::move(result)));
            });
    }

    void Connect(const std::string& action)
    {
        if (action == "link" &&
            QMessageBox::question(
                this, "Bangumi",
                Ui("用外部访问令牌验证账号并关联当前档案？初次关联只允许读取。",
                   "Verify the external token and link this profile? New links are read-only.",
                   "外部トークンを確認し、このプロファイルに連携しますか？ 初期設定は読み取り専用です。"),
                QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        {
            return;
        }
        Run(
            [file = file_, action](std::stop_token stop)
            {
                return bangumi::Account(file, action, true, stop);
            },
            [this](const Json& info)
            {
                AccountView(info);
            });
    }

    void Filter()
    {
        const auto term = search_.text().trimmed();
        for (int i = 0; i < tree_.topLevelItemCount(); ++i)
        {
            auto* row = tree_.topLevelItem(i);
            row->setHidden(!row->text(0).contains(term, Qt::CaseInsensitive));
        }
    }

    void Display(const Json& result, bool retry)
    {
        Clear();
        // 其他入口可能已切换账号或调整字段权限，避免在旧账号标签下展示另一份收藏。
        if (result.at("user_id") != user_)
        {
            ShowAccount(bangumi::Account(file_, "status"));
            status_.setText(ErrorText(Error(7, "ACCOUNT_CHANGED", "账号已变化，请重新预览")));
            return;
        }
        const auto fields = result.at("write_fields").get<std::set<std::string>>();
        for (const auto& [key, box] : grants_)
        {
            box->setChecked(fields.contains(key));
        }
        plan_ = result.at("plan").get<std::string>();
        const QSignalBlocker block(tree_);
        tree_.setUpdatesEnabled(false);
        int count = 0;
        for (const auto& item : result.at("matched"))
        {
            const auto id = Text(item.at("game_id"));
            if (retry && !failed_.contains(id.toStdString()))
            {
                continue;
            }
            auto* parent = new QTreeWidgetItem(&tree_);
            parent->setText(0, Text(item.at("title")) + "   ·   " + Text(item.at("subject_title")) + "   #" +
                                   Text(item.at("subject_id")));
            parent->setData(0, Qt::UserRole, id);
            parent->setFirstColumnSpanned(true);
            bool changed = false;
            for (const auto& [field, diff] : item.at("fields").items())
            {
                auto* row = new QTreeWidgetItem(parent);
                row->setText(0, Field(field));
                row->setData(0, Qt::UserRole, QString::fromStdString(field));
                row->setText(1, Value(field, diff.at("local")));
                row->setText(2, Value(field, diff.at("remote")));
                row->setText(3, Direction(diff.at("direction")));
                if (diff.at("direction") != "equal")
                {
                    changed = true;
                    row->setCheckState(4, Qt::Unchecked);
                    if (diff.at("can_upload").get<bool>())
                    {
                        row->setCheckState(5, Qt::Unchecked);
                    }
                }
            }
            parent->setExpanded(changed);
            ++count;
        }
        if (!retry)
        {
            for (const auto& item : result.at("unmatched"))
            {
                auto* row = new QTreeWidgetItem(&tree_);
                row->setFirstColumnSpanned(true);
                row->setText(0, QString(Ui("待关联", "Unmatched", "未連携")) + "   ·   " +
                                    Text(item.at("title")) + "   #" + Text(item.at("subject_id")));
            }
        }
        Filter();
        tree_.setUpdatesEnabled(true);
        status_.setText(QString(Ui("匹配 %1 部，待关联 %2 部。请在作品资料中核对待关联条目。",
                                   "%1 matched, %2 unmatched. Link missing entries in Metadata.",
                                   "一致 %1 件、未連携 %2 件。作品情報で連携してください。"))
                            .arg(count)
                            .arg(retry ? 0 : result.at("unmatched").size()));
    }

    void Preview(bool retry)
    {
        Clear();
        search_.clear();
        Run(
            [file = file_](std::stop_token stop)
            {
                return bangumi::Preview(file, stop);
            },
            [this, retry](const Json& plan)
            {
                Display(plan, retry);
            });
    }

    void Applied(const Json& result)
    {
        failed_.clear();
        QStringList errors;
        for (const auto& item : result.at("items"))
        {
            if (!item.at("ok").get<bool>())
            {
                const auto id = Text(item.at("game_id"));
                failed_.insert(id.toStdString());
                const auto& error = item.at("error");
                errors << id.left(8) + "   " +
                              ErrorText(Error(error.at("exit_code"), error.at("code"), error.at("message")));
            }
        }
        retry_.setVisible(!failed_.empty());
        Clear();
        detail_.setPlainText(errors.join("\n"));
        status_.setText(
            QString(Ui("已完成 %1 部，失败或已停止 %2 部。", "%1 completed, %2 failed or stopped.",
                       "完了 %1 件、失敗または停止 %2 件。"))
                .arg(result.at("items").size() - failed_.size())
                .arg(failed_.size()));
    }

    void Apply()
    {
        bangumi::Request request;
        request.plan = plan_;
        QStringList lines;
        bool uploads = false;
        for (int i = 0; i < tree_.topLevelItemCount(); ++i)
        {
            auto* parent = tree_.topLevelItem(i);
            for (int j = 0; j < parent->childCount(); ++j)
            {
                auto* row = parent->child(j);
                const bool send = row->checkState(5) == Qt::Checked;
                if (!send && row->checkState(4) != Qt::Checked)
                {
                    continue;
                }
                uploads |= send;
                request.selected.emplace_back(parent->data(0, Qt::UserRole).toString().toStdString(),
                                              row->data(0, Qt::UserRole).toString().toStdString(),
                                              send ? "upload" : "download");
                const auto empty = QString(Ui("（清空）", "(clear)", "（消去）"));
                auto value = row->text(send ? 1 : 2);
                lines << parent->text(0) + "   ·   " + row->text(0) + "\n" +
                             (send ? Ui("写回 Bangumi", "Write to Bangumi", "Bangumi に書き込む")
                                   : Ui("导入本机", "Import locally", "端末に取り込む")) +
                             QString("   →   ") + (value.isEmpty() ? empty : value) + "\n";
            }
        }
        if (request.selected.empty())
        {
            status_.setText(Ui("请勾选要导入或写回的字段。", "Select fields to import or write back.",
                               "取り込む項目か書き込む項目を選んでください。"));
            return;
        }
        if (uploads)
        {
            lines.prepend(Ui("包含站点写回。已发出的请求无法撤回，请逐项核对。\n",
                             "Includes updates to Bangumi. Sent requests cannot be recalled.\n",
                             "Bangumi への書き込みを含みます。送信後は取り消せません。\n"));
        }
        if (!Confirm(this, account_.text(), lines.join("\n")))
        {
            return;
        }
        request.confirmed = true;
        Run(
            [file = file_, request](std::stop_token stop)
            {
                auto selected = request;
                selected.stop = stop;
                return bangumi::Apply(file, selected);
            },
            [this](const Json& result)
            {
                Applied(result);
            });
    }

    void reject() override
    {
        if (busy_)
        {
            stop_.request_stop();
            status_.setText(Ui("正在停止。已发出的请求需要等待结果。", "Stopping after the current request…",
                               "現在の通信が終わり次第停止します。"));
            return;
        }
        QDialog::reject();
    }

  public:
    CollectionDialog(QWidget* parent, const std::filesystem::path& file) : QDialog(parent), file_(file)
    {
        setWindowTitle(Ui("Bangumi 游戏收藏", "Bangumi game collection", "Bangumi ゲームコレクション"));
        setProperty("libraryReport", true);
        resize(960, 665);
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(&page_, 1);
        auto* content = new QVBoxLayout(&page_);
        content->setContentsMargins(0, 0, 0, 0);
        auto* account = new QHBoxLayout;
        content->addLayout(account);
        account->addWidget(&account_, 1);
        account->addWidget(&link_);
        account->addWidget(&check_);
        account->addWidget(&unlink_);
        link_.setObjectName("linkAccount");
        unlink_.setObjectName("unlinkAccount");
        connect(&link_, &QPushButton::clicked, this,
                [this]
                {
                    Connect("link");
                });
        connect(&check_, &QPushButton::clicked, this,
                [this]
                {
                    Connect("check");
                });
        connect(
            &unlink_, &QPushButton::clicked, this,
            [this]
            {
                if (QMessageBox::question(
                        this, "Bangumi",
                        Ui("解除本档案的关联和写回授权？保留导入内容与外部凭据。",
                           "Unlink and revoke write access? Imported records and external credentials will "
                           "be kept.",
                           "連携と書き込み権限を解除しますか？ 取り込んだ内容と外部の認証情報は残ります。"),
                        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) == QMessageBox::Yes)
                {
                    ShowAccount(bangumi::Account(file_, "unlink", true));
                }
            });
        auto* help = new QLabel(
            Ui("令牌可由 Windows 通用凭据 AtriBox/metadata/bangumi 或环境变量 ATRIBOX_BANGUMI_TOKEN 提供。",
               "Use Windows credential AtriBox/metadata/bangumi or the ATRIBOX_BANGUMI_TOKEN environment "
               "variable.",
               "Windows 汎用資格情報 AtriBox/metadata/bangumi または環境変数 ATRIBOX_BANGUMI_TOKEN "
               "を使用します。"));
        help->setWordWrap(true);
        help->setTextInteractionFlags(Qt::TextSelectableByMouse);
        content->addWidget(help);
        auto* permissions = new QHBoxLayout;
        content->addLayout(permissions);
        permissions->addWidget(new QLabel(Ui("允许写回", "Allow updates", "書き込みを許可")));
        auto* save = &save_;
        save->setObjectName("saveGrants");
        for (const auto* name : {"status", "rating", "tags", "comment"})
        {
            auto* box = new QCheckBox(Field(name));
            grants_[name] = box;
            box->setObjectName(name);
            permissions->addWidget(box);
            connect(box, &QCheckBox::clicked, this,
                    [this, save]
                    {
                        Clear();
                        preview_.setEnabled(false);
                        retry_.hide();
                        save->setEnabled(true);
                        status_.setText(Ui("请保存权限或重新检查账号后再预览。",
                                           "Save permissions or check the account again before previewing.",
                                           "権限を保存するか、アカウントを再確認してください。"));
                    });
        }
        permissions->addStretch();
        permissions->addWidget(save);
        connect(save, &QPushButton::clicked, this, &CollectionDialog::Authorize);
        auto* controls = new QHBoxLayout;
        content->addLayout(controls);
        search_.setPlaceholderText(Ui("筛选作品或条目号，保留已勾选项",
                                      "Filter by title or ID. Selections are kept.",
                                      "作品名や ID で絞り込み（選択は維持）"));
        controls->addWidget(&search_, 1);
        connect(&search_, &QLineEdit::textChanged, this, &CollectionDialog::Filter);
        preview_.setObjectName("previewCollection");
        retry_.setObjectName("retryCollection");
        controls->addWidget(&preview_);
        controls->addWidget(&retry_);
        connect(&preview_, &QPushButton::clicked, this,
                [this]
                {
                    Preview(false);
                });
        connect(&retry_, &QPushButton::clicked, this,
                [this]
                {
                    Preview(true);
                });
        tree_.setHeaderLabels(QStringList()
                              << Ui("作品 / 字段", "Game / Field", "作品 / 項目")
                              << Ui("本机", "Local", "端末") << "Bangumi" << Ui("差异", "Difference", "差分")
                              << Ui("导入", "Import", "取込") << Ui("写回", "Upload", "送信"));
        tree_.setObjectName("collectionDiff");
        tree_.setUniformRowHeights(true);
        tree_.header()->setStretchLastSection(false);
        tree_.setColumnWidth(0, 150);
        tree_.header()->setSectionResizeMode(1, QHeaderView::Stretch);
        tree_.header()->setSectionResizeMode(2, QHeaderView::Stretch);
        for (int i = 3; i < 6; ++i)
        {
            tree_.header()->setSectionResizeMode(i, QHeaderView::ResizeToContents);
        }
        content->addWidget(&tree_, 1);
        connect(&tree_, &QTreeWidget::itemChanged, this,
                [this](QTreeWidgetItem* row, int column)
                {
                    if ((column == 4 || column == 5) && row->checkState(column) == Qt::Checked)
                    {
                        const QSignalBlocker block(tree_);
                        if (row->checkState(column == 4 ? 5 : 4) == Qt::Checked)
                        {
                            row->setCheckState(column == 4 ? 5 : 4, Qt::Unchecked);
                        }
                    }
                    apply_.setEnabled(!plan_.empty());
                });
        detail_.setReadOnly(true);
        detail_.setMaximumHeight(100);
        content->addWidget(&detail_);
        connect(&tree_, &QTreeWidget::currentItemChanged, this,
                [this](const QTreeWidgetItem* row)
                {
                    detail_.clear();
                    if (row && row->parent())
                    {
                        detail_.setPlainText(QString(Ui("本机", "Local", "端末")) + "\n" + row->text(1) +
                                             "\n\nBangumi\n" + row->text(2));
                    }
                });
        auto* footer = new QHBoxLayout;
        layout->addLayout(footer);
        status_.setTextFormat(Qt::PlainText);
        status_.setWordWrap(true);
        footer->addWidget(&status_, 1);
        apply_.setObjectName("applyCollection");
        apply_.setAutoDefault(false);
        close_.setObjectName("closeCollection");
        footer->addWidget(&apply_);
        footer->addWidget(&close_);
        connect(&apply_, &QPushButton::clicked, this, &CollectionDialog::Apply);
        connect(&close_, &QPushButton::clicked, this, &CollectionDialog::reject);
        ShowAccount(bangumi::Account(file_, "status"));
    }
};
} // namespace

void ManageBangumi(QWidget* parent, const std::filesystem::path& file)
{
    CollectionDialog(parent, file).exec();
}
