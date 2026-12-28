#include "application/journal.hpp"
#include "components/widgets.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSpinBox>

namespace
{
using namespace atri;
using Json = Journal::Json;
QString Text(const Json& value)
{
    return QString::fromStdString(value.get<std::string>());
}

void SnapshotChoices(QComboBox& choices, const Json& snapshots)
{
    choices.addItem(Ui("不关联", "None", "なし"), "");
    for (const auto& item : snapshots)
    {
        const auto id = Text(item.at("id"));
        const auto label = Text(item.at("edition_name")) + " · " + Text(item.at("created_at")) + "  " +
                           Text(item.at("name")) + " · " + id.left(8);
        choices.addItem(label, id);
        choices.setItemData(choices.count() - 1, Text(item.at("edition_id")), Qt::UserRole + 1);
        choices.setItemData(choices.count() - 1, label.toHtmlEscaped() + "  " + id, Qt::ToolTipRole);
    }
    choices.setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
}
} // namespace

void LibraryWindow::EditReview()
{
    if (!Current())
    {
        return;
    }
    const auto id = Current()->id;
    const Journal journal(library_.File());
    const auto result = journal.Personal(id);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
        Refresh();
        return;
    }
    const auto& record = std::get<Json>(result);
    QDialog dialog(this);
    dialog.setWindowTitle(Ui("个人评价与笔记", "My review and notes", "個人評価とメモ"));
    dialog.resize(520, 490);
    QFormLayout form(&dialog);
    form.setContentsMargins(22, 22, 22, 22);
    form.setSpacing(14);
    QSpinBox rating;
    rating.setRange(0, 10);
    rating.setSpecialValueText(Ui("未评分", "Unrated", "未評価"));
    rating.setValue(record.at("rating"));
    form.addRow(Ui("个人评分", "My rating", "個人評価"), &rating);
    QStringList values;
    for (const auto& tag : record.at("tags"))
    {
        values << Text(tag);
    }
    QPlainTextEdit tags(values.join("\n"));
    tags.setPlaceholderText(Ui("每行一个个人标签", "One tag per line", "タグは1行に1つ"));
    tags.setMaximumHeight(100);
    form.addRow(Ui("个人标签", "My tags", "個人タグ"), &tags);
    QPlainTextEdit comment(Text(record.at("comment")));
    comment.setPlaceholderText(Ui("可单独选择同步到 Bangumi，保存时仅写入本机",
                                  "Saved locally. Can be shared separately with Bangumi.",
                                  "端末に保存します。別途 Bangumi と同期できます。"));
    comment.setMaximumHeight(90);
    form.addRow(Ui("短评", "Comment", "短評"), &comment);
    QPlainTextEdit note(Text(record.at("note")));
    form.addRow(Ui("作品笔记", "Notes", "作品メモ"), &note);
    QDialogButtonBox buttons;
    auto* save = buttons.addButton(Ui("保存", "Save", "保存"), QDialogButtonBox::AcceptRole);
    buttons.addButton(Ui("取消", "Cancel", "キャンセル"), QDialogButtonBox::RejectRole);
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(save, &QPushButton::clicked, &dialog,
            [&]
            {
                Review review;
                review.rating = rating.value();
                review.note = note.toPlainText().toStdString();
                review.comment = comment.toPlainText().toStdString();
                for (const auto& tag : tags.toPlainText().split('\n'))
                {
                    if (!tag.trimmed().isEmpty())
                    {
                        review.tags.push_back(tag.trimmed().toStdString());
                    }
                }
                const auto saved = journal.SetPersonal(id, record.at("revision"), review);
                if (const auto* error = std::get_if<Error>(&saved))
                {
                    // 冲突时保留表单内容，玩家可复制未保存的笔记。
                    Report(*error);
                    return;
                }
                dialog.accept();
            });
    dialog.exec();
    Refresh(id);
}

void LibraryWindow::ShowJournal()
{
    if (!Current())
    {
        return;
    }
    const auto game = *Current();
    Journal journal(library_.File());
    QDialog dialog(this);
    dialog.setWindowTitle(Ui("路线与笔记", "Routes and notes", "ルート・メモ"));
    dialog.setMinimumWidth(545);
    auto* form = new QFormLayout(&dialog);
    form->setContentsMargins(22, 22, 22, 22);
    form->setSpacing(12);
    QCheckBox reveal(Ui("展开剧透", "Reveal spoilers", "ネタバレを表示"));
    QComboBox routes, status, snapshots;
    QLineEdit name, date;
    name.setObjectName("routeName");
    auto metadata = library_.GetMetadata(game.id);
    if (auto* records = std::get_if<Metadata>(&metadata))
    {
        const auto people =
            QString::fromStdString(records->fields["characters"].value + "\n" + records->fields["cast"].value)
                .trimmed();
        if (!people.isEmpty())
        {
            auto* cast = new QPlainTextEdit(people);
            cast->setReadOnly(true);
            cast->setMaximumHeight(84);
            form->addRow(Ui("角色与声优", "Characters / cast", "キャラクター・声優"), cast);
        }
    }
    form->addRow(&reveal);
    form->addRow(Ui("路线", "Route", "ルート"), &routes);
    form->addRow(Ui("名称", "Name", "名前"), &name);
    AddStatuses(status);
    for (const auto* code : {"paused", "dropped"})
    {
        status.addItem(StatusFor(code).name, code);
    }
    form->addRow(Ui("状态", "Status", "状態"), &status);
    date.setPlaceholderText("YYYY-MM-DD");
    form->addRow(Ui("日期", "Date", "日付"), &date);
    QSpinBox rating;
    rating.setRange(0, 10);
    rating.setSpecialValueText(Ui("未评分", "Unrated", "未評価"));
    form->addRow(Ui("路线评分", "Route rating", "ルート評価"), &rating);
    const auto choices = journal.Snapshots(game.id);
    if (const auto* error = std::get_if<Error>(&choices))
    {
        Report(*error);
        return;
    }
    SnapshotChoices(snapshots, std::get<Json>(choices));
    form->addRow(Ui("快照", "Snapshot", "スナップショット"), &snapshots);
    QPlainTextEdit note;
    note.setMaximumHeight(142);
    form->addRow(Ui("笔记", "Notes", "メモ"), &note);
    QCheckBox spoiler(
        Ui("隐藏整条路线的剧透", "Hide this route as a spoiler", "このルートをネタバレとして隠す"));
    form->addRow(&spoiler);
    auto* actions = new QHBoxLayout;
    QPushButton del(Ui("删除路线", "Delete route", "ルートを削除")),
        save(Ui("保存路线", "Save route", "保存"));
    SetRole(del, desktop::ButtonRole::Destructive);
    save.setObjectName("primary");
    SetRole(save, desktop::ButtonRole::Primary);
    actions->addWidget(&del);
    actions->addStretch();
    actions->addWidget(&save);
    form->addRow(actions);
    Json records;
    auto select = [&]
    {
        const auto i = routes.currentIndex() - 1;
        const Json item = i < 0 ? Json::object() : records.at("items").at(i);
        const bool visible = i < 0 || item.contains("id");
        for (auto* widget : dialog.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        {
            if (widget != &reveal && widget != &routes)
            {
                widget->setEnabled(visible);
            }
        }
        del.setEnabled(i >= 0 && visible);
        name.setText(Text(item.value("name", "")));
        note.setPlainText(Text(item.value("note", "")));
        date.setText(Text(item.value("date", "")));
        rating.setValue(item.value("rating", 0));
        status.setCurrentIndex(status.findData(Text(item.value("status", "unplayed"))));
        snapshots.setCurrentIndex(snapshots.findData(Text(item.value("snapshot", ""))));
        spoiler.setChecked(item.value("spoiler", false));
    };
    auto reload = [&]
    {
        auto result = journal.Routes(game.id, reveal.isChecked());
        if (auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            dialog.reject();
            return false;
        }
        records = std::get<Json>(result);
        const QSignalBlocker block(routes);
        routes.clear();
        routes.addItem(Ui("＋ 新建路线", "＋ New route", "＋ 新規ルート"));
        for (const auto& row : records.at("items"))
        {
            routes.addItem(row.contains("name")
                               ? Text(row.at("name"))
                               : QString(Ui("已隐藏剧透", "Spoiler hidden", "ネタバレ非表示")));
        }
        routes.setCurrentIndex(routes.count() > 1 ? 1 : 0);
        select();
        return true;
    };
    auto submit = [&](bool remove)
    {
        Route route;
        if (routes.currentIndex() > 0)
        {
            route.id = records.at("items").at(routes.currentIndex() - 1).at("id");
        }
        route.name = name.text().toStdString();
        route.date = date.text().trimmed().toStdString();
        route.note = note.toPlainText().toStdString();
        route.status = status.currentData().toString().toStdString();
        route.rating = rating.value();
        route.snapshot = snapshots.currentData().toString().toStdString();
        route.spoiler = spoiler.isChecked();
        if ((remove || route.status == "completed") &&
            QMessageBox::question(&dialog, brandName,
                                  remove ? Ui("删除这条路线？", "Delete this route?", "削除しますか？")
                                         : Ui("确认这条路线已通关？", "Confirm route completion?",
                                              "このルートをクリア済みにしますか？")) != QMessageBox::Yes)
        {
            return;
        }
        auto result = journal.Edit(game.id, records.at("revision"), route, remove, true);
        if (auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        dialog.accept();
    };
    connect(&reveal, &QCheckBox::toggled, &dialog, reload);
    connect(&routes, &QComboBox::currentIndexChanged, &dialog, select);
    connect(&del, &QPushButton::clicked, &dialog,
            [&]
            {
                submit(true);
            });
    connect(&save, &QPushButton::clicked, &dialog,
            [&]
            {
                submit(false);
            });
    if (reload())
    {
        dialog.exec();
    }
    Refresh(game.id);
}

void LibraryWindow::ShowGallery(const std::string& filter)
{
    if (!Current())
    {
        return;
    }
    const auto game = Current()->id;
    Journal journal(library_.File());
    const auto choices = journal.Snapshots(game);
    if (const auto* error = std::get_if<Error>(&choices))
    {
        Report(*error);
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(
        Ui("截图 · Ctrl+Alt+F9", "Screenshots · Ctrl+Alt+F9", "スクリーンショット · Ctrl+Alt+F9"));
    dialog.resize(800, 560);
    auto* box = new QVBoxLayout(&dialog);
    auto* row = new QHBoxLayout;
    QComboBox shots;
    shots.setObjectName("galleryShots");
    QCheckBox reveal(Ui("展开剧透", "Reveal spoilers", "ネタバレを表示"));
    QSpinBox zoom;
    zoom.setRange(10, 300);
    zoom.setValue(100);
    zoom.setSingleStep(10);
    zoom.setSuffix("%");
    row->addWidget(&shots, 1);
    row->addWidget(&reveal);
    row->addWidget(&zoom);
    box->addLayout(row);
    auto* link = new QHBoxLayout;
    QComboBox snapshots;
    snapshots.setObjectName("gallerySnapshot");
    SnapshotChoices(snapshots, std::get<Json>(choices));
    QPushButton locate(Ui("查看快照", "Show snapshot", "スナップショットを表示"));
    locate.setObjectName("locateSnapshot");
    locate.setVisible(filter.empty());
    link->addWidget(desktop::Label(Ui("关联快照", "Linked snapshot", "関連するスナップショット"),
                                   desktop::TextRole::Body));
    link->addWidget(&snapshots, 1);
    link->addWidget(&locate);
    box->addLayout(link);
    QScrollArea view;
    view.setAlignment(Qt::AlignCenter);
    auto* image = desktop::Label({}, desktop::TextRole::Empty);
    view.setWidget(image);
    box->addWidget(&view, 1);
    auto* actions = new QHBoxLayout;
    QCheckBox spoiler(Ui("剧透", "Spoiler", "ネタバレ")),
        background(Ui("详情背景", "Details background", "詳細の背景"));
    QPushButton save(Ui("应用", "Apply", "適用")), exportImage(Ui("导出 PNG", "Export PNG", "PNG 書き出し"));
    save.setObjectName("primary");
    SetRole(save, desktop::ButtonRole::Primary);
    actions->addWidget(&spoiler);
    actions->addWidget(&background);
    actions->addStretch();
    actions->addWidget(&exportImage);
    actions->addWidget(&save);
    box->addLayout(actions);
    Json records;
    QPixmap original;
    std::string jump;
    int program = -1;
    const auto updateLink = [&]
    {
        const auto edition = snapshots.currentData(Qt::UserRole + 1).toString();
        program = edition.isEmpty() ? -1 : programs_->findData(edition, editionRole);
        if (!edition.isEmpty() && programs_->currentData(editionRole).toString() == edition)
        {
            program = programs_->currentIndex();
        }
        locate.setEnabled(program >= 0 && !programs_->itemData(program).toString().isEmpty());
        snapshots.setToolTip(snapshots.currentText().toHtmlEscaped());
    };
    auto resizeImage = [&]
    {
        if (!original.isNull())
        {
            const auto size = original.size() * (zoom.value() / 100.0);
            if (static_cast<qint64>(size.width()) * size.height() > 64000000)
            {
                return;
            }
            image->setPixmap(original.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }
        image->adjustSize();
    };
    auto select = [&]
    {
        const auto i = shots.currentIndex() < 0 ? -1 : shots.currentData().toInt();
        const Json item = i < 0 ? Json::object() : records.at("items").at(i);
        original = QPixmap();
        image->clear();
        if (item.contains("id"))
        {
            try
            {
                original.load(PathText(journal.Picture(item.at("id"))));
            }
            catch (const Error& e)
            {
                Report(e);
            }
            catch (const std::filesystem::filesystem_error&)
            {
                original = QPixmap();
            }
        }
        spoiler.setChecked(item.value("spoiler", false));
        background.setChecked(item.value("background", false));
        // 切换图片时移除上一张图的占位项，关闭剧透后不能保留其快照编号。
        if (snapshots.count() > static_cast<int>(std::get<Json>(choices).size()) + 1)
        {
            snapshots.removeItem(snapshots.count() - 1);
        }
        const auto snapshot = Text(item.value("snapshot", ""));
        if (snapshots.findData(snapshot) < 0)
        {
            snapshots.addItem(Ui("本机暂不可用 · ", "Not available locally · ", "端末にありません · ") +
                                  snapshot.left(8),
                              snapshot);
        }
        snapshots.setCurrentIndex(snapshots.findData(snapshot));
        snapshots.setEnabled(item.contains("id"));
        updateLink();
        if (original.isNull())
        {
            image->setText(i < 0 ? Ui("请在设置里启用截图快捷键", "Enable the capture hotkey in Settings",
                                      "設定で撮影キーを有効にしてください")
                           : item.contains("id") ? Ui("无法读取图片", "Image unavailable", "画像がありません")
                                                 : Ui("已隐藏剧透", "Spoiler hidden", "ネタバレ非表示"));
        }
        else
        {
            zoom.setValue(qBound(10, qMin(74000 / original.width(), 41000 / original.height()), 100));
        }
        save.setEnabled(item.contains("id"));
        exportImage.setEnabled(!original.isNull());
        spoiler.setEnabled(item.contains("id"));
        background.setEnabled(item.contains("id") && !spoiler.isChecked());
        resizeImage();
    };
    auto reload = [&]
    {
        auto result = journal.Gallery(game, reveal.isChecked());
        if (auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            dialog.reject();
            return false;
        }
        records = std::get<Json>(result);
        const QSignalBlocker block(shots);
        shots.clear();
        const auto& items = records.at("items");
        for (std::size_t i = 0; i < items.size(); ++i)
        {
            const auto& item = items.at(i);
            if (!filter.empty() && item.value("snapshot", "") != filter)
            {
                continue;
            }
            shots.addItem(item.contains("id") ? Text(item.at("created_at"))
                                              : QString(Ui("剧透", "Spoiler", "ネタバレ")),
                          static_cast<int>(i));
        }
        select();
        return true;
    };
    connect(&reveal, &QCheckBox::toggled, &dialog, reload);
    connect(&shots, &QComboBox::currentIndexChanged, &dialog, select);
    connect(&snapshots, &QComboBox::currentIndexChanged, &dialog, updateLink);
    connect(&locate, &QPushButton::clicked, &dialog,
            [&]
            {
                jump = snapshots.currentData().toString().toStdString();
                dialog.accept();
            });
    connect(&zoom, &QSpinBox::valueChanged, &dialog, resizeImage);
    connect(&spoiler, &QCheckBox::toggled, &dialog,
            [&](bool checked)
            {
                if (checked)
                {
                    background.setChecked(false);
                }
                background.setDisabled(checked);
            });
    connect(&save, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto& item = records.at("items").at(shots.currentData().toInt());
                auto result =
                    journal.Mark(game, records.at("revision"), item.at("id"), spoiler.isChecked(),
                                 background.isChecked(), snapshots.currentData().toString().toStdString());
                if (auto* error = std::get_if<Error>(&result))
                {
                    Report(*error);
                    return;
                }
                dialog.accept();
            });
    connect(&exportImage, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto path = QFileDialog::getSaveFileName(&dialog, "PNG", "ATRIBOX.png", "PNG (*.png)");
                if (!path.isEmpty())
                {
                    const auto checked = library_.Show(game, records.at("revision").get<std::int64_t>());
                    if (auto* error = std::get_if<Error>(&checked))
                    {
                        Report(*error);
                        return;
                    }
                    QSaveFile output(path);
                    if (!output.open(QIODevice::WriteOnly) || !original.save(&output, "PNG") ||
                        !output.commit())
                    {
                        QMessageBox::warning(&dialog, brandName, output.errorString());
                    }
                }
            });
    if (reload())
    {
        dialog.exec();
    }
    if (!jump.empty() && Current() && Current()->id == game)
    {
        programs_->setCurrentIndex(program);
        ShowSaves(jump);
    }
    else if (filter.empty())
    {
        Refresh(game);
    }
}
