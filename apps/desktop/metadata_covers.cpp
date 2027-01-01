#include "metadata_covers.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "components/layouts.hpp"
#include "components/widgets.hpp"
#include "metadata_request.hpp"
#include "subject.hpp"

#include <QMessageBox>
#include <QSignalBlocker>
#include <QVBoxLayout>

using namespace atri;

namespace
{
constexpr int urlRole = Qt::UserRole + 1;
constexpr int readOnlyRole = Qt::UserRole + 2;
} // namespace

MetadataCovers::MetadataCovers(const Library& library, const Metadata& info, const MetadataRequests& sources,
                               bool related)
    : library_(library), info_(info), sources_(sources), related_(related),
      directory_(PathText(library.File().parent_path())), id_(QString::fromStdString(info.game_id)), cache_(6)
{
    auto* row = new QHBoxLayout(this);
    auto* column = new QVBoxLayout;
    for (auto* image : {&current_, &preview_})
    {
        image->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        image->setAlignment(Qt::AlignCenter);
        desktop::SetupMessage(*image);
    }
    current_.setObjectName("metadataCover");
    if (!related_)
    {
        auto* local = new QVBoxLayout;
        local->addWidget(
            desktop::Label(Ui("当前展示封面", "Current cover", "現在の表紙"), desktop::TextRole::CardTitle));
        local->addWidget(&current_, 1);
        auto* columns = desktop::Columns("coverPanes");
        row->addWidget(columns);
        current_.setMinimumWidth(120);
        columns->addWidget(desktop::Pane(local));
        columns->addWidget(desktop::Pane(column));
        desktop::RememberWidths(*columns, directory_ + "/desktop.ini", QList<int>() << 340 << 340);
        ShowLocal();
    }
    else
    {
        row->addLayout(column);
    }
    column->addWidget(
        desktop::Label(Ui("封面预览", "Cover preview", "表紙プレビュー"), desktop::TextRole::CardTitle));
    choices_.setObjectName("metadataCoverSource");
    choices_.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    choices_.setPlaceholderText(Ui("选择封面来源…", "Choose a cover source…", "表紙の取得元を選択…"));
    column->addWidget(&choices_);
    preview_.setObjectName("metadataCoverPreview");
    column->addWidget(&preview_, 3);
    retry_.setText(Ui("重新加载封面", "Retry cover", "表紙を再取得"));
    column->addWidget(&retry_);
    use_.setObjectName("useMetadataCover");
    SetRole(use_, desktop::ButtonRole::Primary);
    use_.setToolTip(Ui("替换本地图片并重置裁剪，保留资料和来源顺序。",
                       "Replace the local image and reset cropping. Keep metadata and source priorities.",
                       "画像を置き換え、切り抜きをリセットします。作品情報と優先順位は保持します。"));
    column->addWidget(&use_);
    use_.setVisible(!related_);
    connect(&choices_, &QComboBox::currentIndexChanged, this, &MetadataCovers::Load);
    connect(&retry_, &QPushButton::clicked, this, &MetadataCovers::Load);
    connect(&use_, &QPushButton::clicked, this, &MetadataCovers::Use);
    Reset();
}

MetadataCovers::~MetadataCovers()
{
    request_.request_stop();
}

void MetadataCovers::ShowLocal()
{
    const auto image = ReadCover(CoverPath(directory_, id_));
    if (image.isNull())
    {
        current_.setText(Ui("尚未设置封面", "No local cover", "表紙は未設定です"));
        return;
    }
    const QSettings settings(directory_ + "/desktop.ini", QSettings::IniFormat);
    current_.setPixmap(QPixmap::fromImage(CropCover(image, settings.value("crop/" + id_).toMap())));
}

void MetadataCovers::Reset()
{
    // 打开窗口或编辑检索词时不联网，也不把当前作品的图片带到关联作品里。
    const QSignalBlocker block(choices_);
    choices_.clear();
    if (!related_ && info_.alternatives.contains("cover"))
    {
        for (const auto& [site, url] : info_.alternatives.at("cover"))
        {
            choices_.addItem(SourceName(site), QString::fromStdString(site));
            choices_.setItemData(choices_.count() - 1, QString::fromStdString(url), urlRole);
        }
    }
    choices_.setCurrentIndex(-1);
    choices_.setEnabled(choices_.count() > 0);
    Load();
}

void MetadataCovers::SelectSaved(const QString& source)
{
    const int index = choices_.findData(source);
    choices_.setCurrentIndex(index);
    if (index < 0)
    {
        preview_.setText(Ui("此来源没有已保存的封面。可尝试预览条目。",
                            "No saved cover for this source. Try previewing the entry.",
                            "この取得元の表紙は未保存です。作品をプレビューしてください。"));
    }
}

void MetadataCovers::Preview(const QString& label, const QString& url, bool canUse)
{
    Reset();
    if (url.isEmpty())
    {
        preview_.setText(Ui("该条目未提供封面", "No cover for this entry", "この作品には表紙がありません"));
        return;
    }
    // 新查到的封面与同站已保存的图片可能不同，保留两项供用户比较。
    const int index = choices_.count();
    {
        const QSignalBlocker block(choices_);
        choices_.addItem(label);
        choices_.setItemData(index, url, urlRole);
        choices_.setItemData(index, !canUse, readOnlyRole);
        choices_.setEnabled(true);
        choices_.setCurrentIndex(index);
    }
    Load();
}

void MetadataCovers::Load()
{
    request_.request_stop();
    selected_ = QImage();
    use_.setText(choices_.currentData(readOnlyRole).toBool()
                     ? Ui("仅供预览", "Preview only", "プレビューのみ")
                     : Ui("设为展示封面", "Use this cover", "この表紙を使用"));
    use_.setEnabled(false);
    retry_.hide();
    choices_.setToolTip(choices_.currentText().toHtmlEscaped());
    const auto url = choices_.currentData(urlRole).toString();
    if (url.isEmpty())
    {
        preview_.setText(choices_.count() ? Ui("选择来源以预览封面", "Select a source to preview its cover",
                                               "取得元を選んで表紙を確認")
                                          : Ui("预览条目时显示封面", "Preview an entry to see its cover",
                                               "作品をプレビューすると表紙が表示されます"));
        return;
    }
    // 缓存仅供本次窗口往返比较。快速切换后，旧请求即使先后返回也不能替换新选择。
    if (const auto* image = cache_.object(url))
    {
        const auto current = library_.Show(info_.game_id, info_.revision);
        if (const auto* error = std::get_if<Error>(&current))
        {
            preview_.setText(ErrorText(*error));
            return;
        }
        Display(*image);
        return;
    }
    preview_.setText(Ui("正在获取封面…", "Loading cover…", "表紙を取得中…"));
    request_ = std::stop_source();
    const auto stop = request_.get_token();
    RunAsync(*this,
             ForVisibleGame(library_, info_, stop,
                            [fetch = sources_.cover, address = url.toStdString()]() -> Result<QImage>
                            {
                                const auto result = fetch(address);
                                if (const auto* error = std::get_if<Error>(&result))
                                {
                                    return *error;
                                }
                                return DecodeCover(std::get<std::string>(result));
                            }),
             [this, stop, url](const Result<QImage>& result)
             {
                 if (stop.stop_requested())
                 {
                     return;
                 }
                 const auto* image = std::get_if<QImage>(&result);
                 if (!image || image->isNull())
                 {
                     preview_.setText(image ? Ui("无法解码封面图片", "Cannot decode the cover image",
                                                 "表紙画像を読み込めません")
                                            : ErrorText(std::get<Error>(result)));
                     retry_.show();
                     return;
                 }
                 cache_.insert(url, new QImage(*image));
                 Display(*image);
             });
}

void MetadataCovers::Display(const QImage& image)
{
    selected_ = image;
    preview_.setPixmap(QPixmap::fromImage(image));
    use_.setEnabled(!related_ && !choices_.currentData(readOnlyRole).toBool());
}

void MetadataCovers::Use()
{
    if (related_ || selected_.isNull() || choices_.currentData(readOnlyRole).toBool())
    {
        return;
    }
    const auto current = library_.Show(info_.game_id, info_.revision);
    if (const auto* error = std::get_if<Error>(&current))
    {
        QMessageBox::warning(this, brandName, ErrorText(*error));
        return;
    }
    // 保存用户看过的那张原图。再次请求同一地址可能返回另一张图片。
    if (!SaveCover(directory_, id_, selected_))
    {
        QMessageBox::warning(this, brandName,
                             Ui("无法保存封面或裁剪设置，请检查档案目录的写入权限。",
                                "Cannot save cover or crop. Check profile write permissions.",
                                "表紙または設定の保存に失敗しました。書き込み権限を確認してください。"));
        return;
    }
    ShowLocal();
    use_.setText(Ui("已设为展示封面", "Cover updated", "表紙を変更しました"));
    use_.setEnabled(false);
}
