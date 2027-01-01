#include "application/sources.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "components/layouts.hpp"
#include "components/widgets.hpp"
#include "cover_preview.hpp"
#include "library_window.hpp"
#include "metadata_request.hpp"
#include "subject.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <set>

using namespace atri;

namespace
{
QStringList Lines(const Metadata& info, const std::string& key, const std::string& source)
{
    const auto values = info.alternatives.find(key);
    if (values == info.alternatives.end() || !values->second.contains(source))
    {
        return QStringList();
    }
    return QString::fromStdString(values->second.at(source)).split('\n', Qt::SkipEmptyParts);
}

void FillCast(QListWidget& list, const Metadata& info, const std::string& source)
{
    list.clear();
    QMap<QString, QStringList> actors;
    QMap<QString, QStringList> portraits;
    auto names = Lines(info, "characters", source);
    QStringList unassigned;
    for (const auto& line : Lines(info, "cast", source))
    {
        const auto split = line.indexOf(" · ");
        if (split <= 0)
        {
            // 有些来源只列出声优名单，不按行号猜测配音关系。
            unassigned << line;
            continue;
        }
        const auto name = line.left(split);
        names << name;
        actors[name] << line.mid(split + 3);
    }
    if (source == "vndb")
    {
        for (const auto& line : Lines(info, "portraits", source))
        {
            const auto split = line.indexOf('\t');
            if (split > 0 && ValidPortraitUrl(line.mid(split + 1).toStdString()))
            {
                const auto name = line.left(split);
                names << name;
                portraits[name] << line.mid(split + 1);
            }
        }
    }
    names.removeDuplicates();
    for (const auto& name : names)
    {
        auto voices = actors.value(name);
        voices.removeDuplicates();
        const auto label = voices.isEmpty() ? name : name + "\n" + voices.join(" / ");
        const auto urls = portraits.value(name);
        // 同名角色可能有不同图片，保留所有选项而不静默覆盖。
        for (int i = 0; i == 0 || i < urls.size(); ++i)
        {
            auto* item = new QListWidgetItem(label, &list);
            item->setToolTip(label.toHtmlEscaped());
            item->setData(Qt::UserRole, urls.value(i));
        }
    }
    if (!unassigned.isEmpty())
    {
        list.addItem(Ui("声优 · 未标角色\n", "Cast · role unspecified\n", "声優・役名なし\n") +
                     unassigned.join(" / "));
    }
    list.setCurrentRow(0);
}
} // namespace

void LibraryWindow::CastSummary(QListWidget& list)
{
    const auto result = library_.GetMetadata(pageGame_);
    if (const auto* info = std::get_if<Metadata>(&result))
    {
        for (const auto* field : {"characters", "cast"})
        {
            if (const auto value = info->fields.find(field); value != info->fields.end())
            {
                FillCast(list, *info, value->second.source);
                return;
            }
        }
    }
    else
    {
        list.addItem(ErrorText(std::get<Error>(result)));
    }
}

void LibraryWindow::ShowCast()
{
    if (!Current())
    {
        return;
    }
    const auto result = library_.GetMetadata(Current()->id);
    if (const auto* error = std::get_if<Error>(&result))
    {
        Report(*error);
        return;
    }
    const auto& info = std::get<Metadata>(result);
    std::set<std::string> sites;
    for (const auto* key : {"characters", "cast", "portraits"})
    {
        if (info.alternatives.contains(key))
        {
            for (const auto& entry : info.alternatives.at(key))
            {
                sites.insert(entry.first);
            }
        }
    }

    QDialog dialog(this);
    dialog.setWindowTitle(Ui("角色与声优 · ", "Characters and cast · ", "キャラクターと声優 · ") +
                          QString::fromStdString(Current()->title));
    dialog.resize(680, 454);
    auto* page = new QVBoxLayout(&dialog);
    QComboBox site;
    site.setObjectName("castSource");
    for (const auto& key : sites)
    {
        site.addItem(SourceName(key), QString::fromStdString(key));
    }
    page->addWidget(&site);
    auto* row = desktop::Columns("castPanes");
    page->addWidget(row, 1);
    QListWidget roles;
    roles.setObjectName("castRoles");
    roles.setWordWrap(true);
    roles.setSpacing(3);
    roles.setMinimumWidth(160);
    row->addWidget(&roles);
    CoverPreview image;
    image.setObjectName("castImage");
    image.setAlignment(Qt::AlignCenter);
    image.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    image.setMinimumWidth(120);
    row->addWidget(&image);
    desktop::RememberWidths(*row, settings_.fileName(), QList<int>() << 390 << 256);
    QLabel status;
    desktop::SetupMessage(status);
    status.setObjectName("castStatus");
    page->addWidget(&status);
    QDialogButtonBox actions(QDialogButtonBox::Close);
    QPushButton fetch;
    fetch.setObjectName("fetchPortrait");
    fetch.setAutoDefault(false);
    actions.addButton(&fetch, QDialogButtonBox::ActionRole);
    page->addWidget(&actions);
    connect(&actions, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    std::stop_source requests;
    QString path;
    const auto show = [&]
    {
        image.clear();
        path.clear();
        const auto* item = roles.currentItem();
        const auto url = item ? item->data(Qt::UserRole).toString() : QString();
        fetch.setVisible(!url.isEmpty());
        if (url.isEmpty())
        {
            status.setText(item ? Ui("未提供角色图片。", "No portrait available.", "画像はありません。")
                                : Ui("暂无人物资料。可在“资料与来源”中预览并更新。",
                                     "No cast data. Preview and update in Metadata.",
                                     "人物情報はありません。作品情報から更新できます。"));
            return;
        }
        // 缓存只属于当前作品，来源路径和角色名不能成为本地文件名。
        const auto key =
            QCryptographicHash::hash(QByteArray::fromStdString(info.game_id) + '\n' + url.toUtf8(),
                                     QCryptographicHash::Sha256)
                .toHex();
        path = QDir(directory_).filePath("portraits/" + QString::fromLatin1(key) + ".png");
        const auto cached = ReadCover(path);
        if (!cached.isNull())
        {
            image.setPixmap(QPixmap::fromImage(cached));
        }
        fetch.setText(cached.isNull() ? Ui("下载此图", "Download image", "画像を取得")
                                      : Ui("更新此图", "Refresh image", "画像を更新"));
        status.setText(
            cached.isNull()
                ? Ui("点击下载时才会请求 VNDB 图片。", "Download to request this image from VNDB.",
                     "取得時のみ VNDB に接続します。")
                : Ui("已显示本地图片。", "Showing the saved image.", "保存済みの画像を表示しています。"));
    };
    const auto fill = [&]
    {
        FillCast(roles, info, site.currentData().toString().toStdString());
        if (!roles.count())
        {
            show();
        }
    };
    connect(&site, &QComboBox::currentIndexChanged, &dialog, fill);
    connect(&roles, &QListWidget::currentItemChanged, &dialog, show);
    connect(&fetch, &QPushButton::clicked, &dialog,
            [&]
            {
                if (path.isEmpty() || !roles.currentItem())
                {
                    return;
                }
                const auto url = roles.currentItem()->data(Qt::UserRole).toString().toStdString();
                const auto busy = [&](bool waiting)
                {
                    roles.setEnabled(!waiting);
                    site.setEnabled(!waiting);
                    fetch.setEnabled(!waiting);
                };
                busy(true);
                status.setText(Ui("正在下载…", "Downloading…", "取得中…"));
                RunAsync(dialog,
                         ForVisibleGame(library_, info, requests.get_token(),
                                        [url]
                                        {
                                            return FetchPortrait(url);
                                        }),
                         [&, busy, target = path](const Result<std::string>& bytes)
                         {
                             busy(false);
                             if (const auto* error = std::get_if<Error>(&bytes))
                             {
                                 status.setText(ErrorText(*error));
                                 return;
                             }
                             if (path != target ||
                                 !std::holds_alternative<Game>(library_.Show(info.game_id, info.revision)))
                             {
                                 dialog.reject();
                                 return;
                             }
                             if (!SaveArtwork(target, DecodeCover(std::get<std::string>(bytes))))
                             {
                                 status.setText(Ui("图片无效或保存失败，请重试。",
                                                   "Invalid image or save failed. Try again.",
                                                   "画像を保存できません。再試行してください。"));
                                 return;
                             }
                             show();
                         });
            });
    fill();
    dialog.exec();
    requests.request_stop();
}
