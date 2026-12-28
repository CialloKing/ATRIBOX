#include "components/widgets.hpp"
#include "sync.hpp"

#include "application/collections.hpp"
#include "application/sync.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "subject.hpp"
#include "task_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace
{
using namespace atri;
using Json = Sync::Json;

QString Text(const Json& value)
{
    return QString::fromStdString(value.get_ref<const std::string&>());
}

QString Label(const std::string& name)
{
    if (name == "title")
    {
        return Ui("标题", "Title", "タイトル");
    }
    if (name == "status")
    {
        return Ui("状态", "Status", "状態");
    }
    if (name == "cover")
    {
        return Ui("封面", "Cover", "表紙");
    }
    if (name.starts_with("screenshot."))
    {
        return Ui("截图 · ", "Screenshot · ", "画像 · ") + QString::fromStdString(name.substr(11, 8));
    }
    if (name == "rating")
    {
        return Ui("个人评分", "My rating", "個人評価");
    }
    if (name == "note")
    {
        return Ui("笔记", "Note", "メモ");
    }
    if (name.starts_with("tag."))
    {
        return Ui("标签 · ", "Tag · ", "タグ · ") + QString::fromStdString(name.substr(4));
    }
    if (name.starts_with("edition."))
    {
        return Ui("版本 · ", "Edition · ", "版 · ") + QString::fromStdString(name.substr(8, 8));
    }
    if (name.starts_with("metadata."))
    {
        const auto& keys = MetadataFields();
        auto it = std::ranges::find(keys, name.substr(9));
        if (it != keys.end())
        {
            return FieldLabels().value(it - keys.begin(), QString::fromStdString(name));
        }
    }
    return QString::fromStdString(name);
}

QString Value(const Json& value)
{
    if (value.is_string())
    {
        const auto text = Text(value);
        return text.isEmpty() ? Ui("（空）", "(empty)", "（空）") : text;
    }
    if (value.is_boolean())
    {
        return value.get<bool>() ? Ui("添加", "Add", "追加") : Ui("移除", "Remove", "削除");
    }
    if (value.is_object())
    {
        if (value.contains("digest") && value.contains("snapshot") && value.at("snapshot").is_string())
        {
            auto line = Text(value.at("created_at"));
            if (value.at("spoiler").get<bool>())
            {
                line += Ui(" · 剧透", " · Spoiler", " · ネタバレ");
            }
            if (value.at("snapshot") != "")
            {
                line += Ui(" · 快照 ", " · Snapshot ", " · 保存 ") + Text(value.at("snapshot")).left(8);
            }
            return line;
        }
        QStringList sources;
        for (const auto& [source, entry] : value.items())
        {
            const auto locked = entry.at("locked").get<bool>() ? Ui("（锁定）", " (locked)", "（固定）") : "";
            sources << SourceName(source) + locked + "  " + Text(entry.at("value"));
        }
        return sources.join("\n");
    }
    return QString::fromStdString(value.dump());
}

QString Version(const std::string& key)
{
    return key == "local"
               ? QString(Ui("本机", "Local", "ローカル"))
               : Ui("远端 · ", "Remote · ", "同期先 · ") + QString::fromStdString(key.substr(0, 12));
}

QString Fields(const Json& names)
{
    QStringList result;
    for (const auto& name : names)
    {
        result << Label(name.get_ref<const std::string&>());
    }
    return result.join(" / ");
}

void Describe(QStringList& lines, const Json& item)
{
    if (item.contains("error"))
    {
        lines << Ui("失败 · ", "Failed · ", "失敗 · ") + Text(item.at("error").at("code"));
        return;
    }
    const auto& up = item.at("upload");
    const auto& down = item.at("download");
    const auto& conflicts = item.at("conflicts");
    if (up.empty() && down.empty() && conflicts.empty())
    {
        lines << Ui("无变化", "No changes", "変更なし");
    }
    if (!up.empty())
    {
        lines << Ui("上传   ", "Upload   ", "送信   ") + Fields(up);
    }
    if (down.is_array() && !down.empty())
    {
        lines << Ui("下载   ", "Download   ", "受信   ") + Fields(down);
    }
    if (down.is_object())
    {
        for (const auto& [field, value] : down.items())
        {
            lines << Ui("下载   ", "Download   ", "受信   ") + Label(field) + "   " + Value(value);
        }
    }
    if (conflicts.is_array() && !conflicts.empty())
    {
        lines << Ui("请按作品处理冲突   ", "Review individually   ", "作品ごとに確認   ") + Fields(conflicts);
    }
}

bool Review(QWidget& parent, const Json& plan, const QString& title, LibrarySync& request)
{
    QDialog dialog(&parent);
    const bool preview = request.preview;
    dialog.setWindowTitle(preview ? Ui("预览个人游戏库", "Preview library sync", "ライブラリの同期を確認")
                                  : Ui("个人游戏库同步结果", "Library sync results", "ライブラリの同期結果"));
    dialog.resize(690, 480);
    QVBoxLayout layout(&dialog);
    const auto mode = Text(plan.at("encrypt"));
    const bool protectedData = mode == "all" || mode == "library" || mode.endsWith(",library");
    QLabel summary;
    desktop::SetupMessage(summary);
    summary.setText(Text(plan.at("remote")) + "   ·   " + title + "   ·   " +
                    (protectedData ? Ui("资料已加密", "Encrypted library", "暗号化あり")
                                   : Ui("资料未加密", "Unencrypted library", "暗号化なし")));
    layout.addWidget(&summary);
    QStringList lines;
    if (preview && (request.cover || request.screenshots))
    {
        lines << Ui("传输原始 PNG，可能包含图片附加信息。裁剪设置留在本机。",
                    "Original PNGs may include embedded metadata. Cropping stays local.",
                    "PNG 原本には追加情報が含まれる場合があります。切り抜き設定は送信しません。");
    }
    if (preview && request.screenshots)
    {
        lines << Ui(
            "包含剧透截图、快照编号与剧透标记。不会传输存档或背景设置。",
            "Includes spoilers, snapshot IDs and spoiler flags. Saves and background settings stay local.",
            "ネタバレ画像・関連する保存 ID・ネタバレ設定を含みます。セーブと背景設定は送信しません。");
    }
    QTableWidget choices(0, 2);
    choices.setHorizontalHeaderLabels(
        {Ui("冲突字段", "Conflict", "競合項目"), Ui("采用版本", "Use version", "採用する版")});
    choices.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    desktop::SetupTable(choices);
    choices.setEditTriggers(QAbstractItemView::NoEditTriggers);
    choices.setMaximumHeight(150);
    if (plan.contains("items"))
    {
        lines << QString(Ui("共 %1 部作品", "%1 games", "%1 作品")).arg(plan.at("items").size());
        if (!preview)
        {
            lines << QString(Ui("失败 %1 项", "%1 failed", "%1 件失敗")).arg(plan.at("failed").get<int>());
        }
        for (const auto& item : plan.at("items"))
        {
            lines << "" << Text(item.at("title")) + "   ·   " + Text(item.at("game_id"));
            Describe(lines, item);
        }
    }
    else
    {
        lines << Text(plan.at("game_id"));
        Describe(lines, plan);
        for (const auto& [field, version] : request.choices)
        {
            lines << Label(field) + "   →   " + Version(version);
        }
        for (const auto& [field, versions] : plan.at("conflicts").items())
        {
            lines << "" << Ui("冲突   ", "Conflict   ", "競合   ") + Label(field);
            const int row = choices.rowCount();
            choices.insertRow(row);
            auto* name = new QTableWidgetItem(Label(field));
            name->setData(Qt::UserRole, QString::fromStdString(field));
            choices.setItem(row, 0, name);
            auto* select = new QComboBox;
            choices.setCellWidget(row, 1, select);
            select->addItem(Ui("保留各版", "Keep all versions", "全ての版を保持"));
            for (const auto& [key, value] : versions.items())
            {
                lines << Version(key) + "   " + Value(value);
                select->addItem(Version(key), QString::fromStdString(key));
            }
        }
    }
    QPlainTextEdit report;
    report.setReadOnly(true);
    report.setPlainText(lines.join("\n"));
    layout.addWidget(&report, 1);
    layout.addWidget(&choices);
    choices.setVisible(preview && choices.rowCount() > 0);
    QDialogButtonBox buttons;
    auto* close =
        buttons.addButton(preview ? Ui("取消", "Cancel", "キャンセル") : Ui("关闭", "Close", "閉じる"),
                          QDialogButtonBox::RejectRole);
    QObject::connect(close, &QPushButton::clicked, &dialog, &QDialog::reject);
    const auto reviewed = request.choices.size();
    if (preview && (!plan.contains("items") || !plan.at("items").empty()))
    {
        auto* apply =
            buttons.addButton(Ui("确认同步", "Confirm sync", "同期する"), QDialogButtonBox::AcceptRole);
        QObject::connect(apply, &QPushButton::clicked, &dialog, &QDialog::accept);
        for (int row = 0; row < choices.rowCount(); ++row)
        {
            auto* select = qobject_cast<QComboBox*>(choices.cellWidget(row, 1));
            QObject::connect(select, &QComboBox::currentIndexChanged, &dialog,
                             [&, apply, row, select]
                             {
                                 const auto field =
                                     choices.item(row, 0)->data(Qt::UserRole).toString().toStdString();
                                 if (select->currentIndex() == 0)
                                 {
                                     request.choices.erase(field);
                                 }
                                 else
                                 {
                                     request.choices[field] = select->currentData().toString().toStdString();
                                 }
                                 apply->setText(request.choices.size() == reviewed
                                                    ? Ui("确认同步", "Confirm sync", "同期する")
                                                    : Ui("重新预览", "Review again", "再確認"));
                             });
        }
    }
    layout.addWidget(&buttons);
    close->setDefault(true);
    return dialog.exec() == QDialog::Accepted;
}

void RefreshCovers(const QString& directory, const Json& plan)
{
    if (!plan.contains("items"))
    {
        if (plan.at("download").contains("cover"))
        {
            InvalidateCover(CoverPath(directory, Text(plan.at("game_id"))));
        }
        return;
    }
    for (const auto& item : plan.at("items"))
    {
        const auto& fields = item.at("download");
        if (item.at("ok").get<bool>() && std::ranges::find(fields, "cover") != fields.end())
        {
            InvalidateCover(CoverPath(directory, Text(item.at("game_id"))));
        }
    }
}

class LibraryDialog
{
    TaskDialog dialog_;
    QComboBox scope_;
    QListWidget games_;
    QCheckBox metadata_{Ui("作品资料", "Metadata", "作品情報")};
    QCheckBox personal_{Ui("评分、笔记与标签", "Rating, notes and tags", "評価、メモとタグ")};
    QCheckBox cover_{Ui("PNG 封面", "PNG cover", "PNG 表紙")};
    QCheckBox screenshots_{Ui("截图与快照关联", "Screenshots and links", "画像と保存の関連")};
    QLabel status_;
    QPushButton preview_{Ui("预览同步", "Preview sync", "同期プレビュー")};
    std::filesystem::path file_;
    std::string remote_, edition_;
    Games local_;
    CollectionList groups_;

    template <typename Work, typename Done> void Run(const QString& message, Work work, Done done)
    {
        dialog_.setEnabled(false);
        status_.setText(message);
        RunAsync(dialog_, std::move(work),
                 [this, done](auto result)
                 {
                     dialog_.setEnabled(true);
                     if (const auto* error = std::get_if<Error>(&result))
                     {
                         status_.setText(ErrorText(*error));
                         return;
                     }
                     status_.clear();
                     done(std::get<0>(std::move(result)));
                 });
    }

    void Update()
    {
        const bool group = scope_.currentIndex() >= 0 && scope_.currentIndex() < int(groups_.size());
        bool selected = games_.currentItem() != nullptr;
        if (group)
        {
            selected = false;
            for (int row = 0; row < games_.count(); ++row)
            {
                if (games_.item(row)->checkState() == Qt::Checked)
                {
                    selected = true;
                    break;
                }
            }
        }
        preview_.setEnabled(selected && (metadata_.isChecked() || personal_.isChecked() ||
                                         cover_.isChecked() || screenshots_.isChecked()));
    }

    void Add(const QString& title, const QString& id, bool group, bool current)
    {
        auto* item = new QListWidgetItem(title + "   ·   " + id.left(8), &games_);
        item->setData(Qt::UserRole, id);
        item->setToolTip(id);
        if (group)
        {
            item->setCheckState(Qt::Checked);
        }
        else if (current || games_.count() == 1)
        {
            games_.setCurrentItem(item);
        }
    }

    void Populate()
    {
        const QSignalBlocker guard(games_);
        games_.clear();
        status_.clear();
        const auto scope = scope_.currentData().toString();
        if (scope == "remote")
        {
            Update();
            Run(
                Ui("正在读取远端作品…", "Reading remote games…", "同期先を確認中…"),
                [file = file_, remote = remote_]
                {
                    return Sync(file).LibraryItems(remote);
                },
                [this](const Json& items)
                {
                    for (const auto& item : items)
                    {
                        const auto title = item.at("conflict").get<bool>()
                                               ? QString(Ui("标题冲突", "Conflicting titles", "タイトル競合"))
                                               : Text(item.at("title"));
                        Add(title, Text(item.at("game_id")), false, false);
                    }
                    status_.setText(items.empty() ? Ui("目标没有可导入的作品。", "No remote games available.",
                                                       "追加可能な作品がありません。")
                                                  : Ui("首次导入须勾选作品资料。",
                                                       "Select metadata to import a new game.",
                                                       "初回は作品情報を選択してください。"));
                    Update();
                });
            return;
        }
        const bool group = scope != "local";
        const auto add = [&](const Game& game)
        {
            const bool current =
                std::ranges::find(game.editions, edition_, &Edition::id) != game.editions.end();
            Add(QString::fromStdString(game.title), QString::fromStdString(game.id), group, current);
        };
        if (group)
        {
            for (const auto& game : groups_.at(scope_.currentIndex()).Select(local_))
            {
                add(game);
            }
            status_.setText(Ui("取消勾选即可排除作品。分类名留在本机。",
                               "Uncheck games to exclude them. Collection names stay local.",
                               "除外する作品のチェックを外してください。分類名は送信しません。"));
        }
        else
        {
            for (const auto& game : local_)
            {
                add(game);
            }
        }
        Update();
    }

    void Exchange(LibrarySync request, const QString& title)
    {
        Run(
            request.preview ? Ui("正在预览…", "Preparing preview…", "プレビュー中…")
                            : Ui("正在同步…", "Syncing…", "同期中…"),
            [file = file_, request]
            {
                return Sync(file).Exchange(request);
            },
            [this, request, title](const Json& plan)
            {
                auto next = request;
                if (!request.preview)
                {
                    if (request.cover)
                    {
                        RefreshCovers(PathText(file_.parent_path()), plan);
                    }
                    Review(dialog_, plan, title, next);
                    dialog_.accept();
                    return;
                }
                if (Review(dialog_, plan, title, next))
                {
                    // 选择冲突版本会改变预览摘要。新结果须再次确认，不沿用旧预览授权。
                    if (next.choices == request.choices)
                    {
                        next.preview = false;
                        next.confirmed = true;
                        next.expectedState = plan.at("sync_state").get<std::string>();
                    }
                    Exchange(std::move(next), title);
                }
            });
    }

    void Preview()
    {
        LibrarySync request;
        request.remote = remote_;
        request.metadata = metadata_.isChecked();
        request.personal = personal_.isChecked();
        request.cover = cover_.isChecked();
        request.screenshots = screenshots_.isChecked();
        request.preview = true;
        const auto scope = scope_.currentData().toString().toStdString();
        if (scope == "local" || scope == "remote")
        {
            request.game = games_.currentItem()->data(Qt::UserRole).toString().toStdString();
            Exchange(std::move(request), games_.currentItem()->text());
            return;
        }
        request.collection = scope;
        for (int row = 0; row < games_.count(); ++row)
        {
            const auto* item = games_.item(row);
            if (item->checkState() != Qt::Checked)
            {
                request.exclude.push_back(item->data(Qt::UserRole).toString().toStdString());
            }
        }
        Exchange(std::move(request), scope_.currentText());
    }

  public:
    LibraryDialog(QWidget& parent, const std::filesystem::path& file, const std::string& remote,
                  const std::string& edition, bool canList)
        : dialog_(&parent), file_(file), remote_(remote), edition_(edition)
    {
        dialog_.setProperty("libraryReport", true);
        dialog_.setWindowTitle(Ui("个人游戏库 · ", "Personal library · ", "個人ライブラリ · ") +
                               QString::fromStdString(remote));
        dialog_.resize(610, 460);
        auto* layout = new QVBoxLayout(&dialog_);
        layout->addWidget(&scope_);
        layout->addWidget(&games_, 1);
        auto* options = new QHBoxLayout;
        screenshots_.setObjectName("syncScreenshots");
        for (auto* option : {&metadata_, &personal_, &cover_, &screenshots_})
        {
            options->addWidget(option);
            QObject::connect(option, &QCheckBox::toggled, &dialog_,
                             [this]
                             {
                                 Update();
                             });
        }
        layout->addLayout(options);
        layout->addWidget(&status_);
        desktop::SetupMessage(status_);
        auto* buttons = new QDialogButtonBox;
        SetRole(preview_, desktop::ButtonRole::Primary);
        buttons->addButton(&preview_, QDialogButtonBox::ActionRole);
        preview_.setEnabled(false);
        auto* cancel = buttons->addButton(Ui("取消", "Cancel", "キャンセル"), QDialogButtonBox::RejectRole);
        cancel->setDefault(true);
        layout->addWidget(buttons);
        QObject::connect(cancel, &QPushButton::clicked, &dialog_, &QDialog::reject);
        QObject::connect(&preview_, &QPushButton::clicked, &dialog_,
                         [this]
                         {
                             Preview();
                         });
        QObject::connect(&games_, &QListWidget::currentRowChanged, &dialog_,
                         [this]
                         {
                             Update();
                         });
        QObject::connect(&games_, &QListWidget::itemChanged, &dialog_,
                         [this]
                         {
                             Update();
                         });
        Run(
            Ui("正在读取本机游戏库…", "Reading library…", "ライブラリを確認中…"),
            [file]() -> Result<std::pair<Games, CollectionList>>
            {
                auto games = Library(file).List();
                if (const auto* error = std::get_if<Error>(&games))
                {
                    return *error;
                }
                auto groups = Collections(file).List();
                if (const auto* error = std::get_if<Error>(&groups))
                {
                    return *error;
                }
                return std::make_pair(std::get<Games>(std::move(games)),
                                      std::get<CollectionList>(std::move(groups)));
            },
            [this, canList](std::pair<Games, CollectionList> data)
            {
                local_ = std::move(data.first);
                groups_ = std::move(data.second);
                for (const auto& group : groups_)
                {
                    scope_.addItem(group.id == "favorites"
                                       ? QString(Ui("★ 收藏夹", "★ Favorites", "★ お気に入り"))
                                       : Ui("分类 · ", "Collection · ", "分類 · ") +
                                             QString::fromStdString(group.name),
                                   QString::fromStdString(group.id));
                }
                scope_.addItem(Ui("本机作品", "Local games", "ローカルの作品"), "local");
                if (canList)
                {
                    scope_.addItem(Ui("远端作品", "Remote games", "同期先の作品"), "remote");
                }
                scope_.setCurrentIndex(scope_.findData("local"));
                QObject::connect(&scope_, &QComboBox::currentIndexChanged, &dialog_,
                                 [this]
                                 {
                                     Populate();
                                 });
                Populate();
            });
    }
    void Open()
    {
        dialog_.exec();
    }
};
} // namespace

void SyncLibrary(QWidget& parent, const std::filesystem::path& file, const std::string& remote,
                 const std::string& edition, bool canList)
{
    LibraryDialog(parent, file, remote, edition, canList).Open();
}
