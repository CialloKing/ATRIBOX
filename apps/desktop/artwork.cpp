#include "artwork.hpp"
#include "application/journal.hpp"
#include "application/library.hpp"
#include "ui.hpp"

#include <QBuffer>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QPixmapCache>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QSettings>
#include <QUuid>

QString CoverPath(const QString& directory, const QString& id)
{
    // 数据库中读到的 ID 不能直接用作相对路径。
    const auto uuid = QUuid::fromString(id);
    if (uuid.isNull())
    {
        return QString();
    }
    return QDir(directory).filePath("covers/" + uuid.toString(QUuid::WithoutBraces) + ".png");
}

namespace
{
// 缓存和代次都只在界面线程访问，后台任务不持有像素图。
unsigned coverGeneration = 0;

// 仅在可见时绘制，颜色和地形由作品身份决定，重命名或切换排序不会改变封面。
QImage Landscape(const QString& id)
{
    QRandomGenerator random(static_cast<quint32>(qHash(id, 0)));
    // clang-format off
    static constexpr const char* palettes[][4] =
    {
        {"#164d9b", "#70cbee", "#ffe9cb", "#16345e"},
        {"#573b90", "#ed859e", "#ffe5a6", "#382d65"},
        {"#152656", "#507eca", "#f8b8b6", "#142346"},
        {"#167486", "#89dccc", "#fff8cf", "#14475a"},
        {"#362e78", "#937dd5", "#ffd4cd", "#281b54"},
        {"#ad495c", "#ffad75", "#ffedb7", "#512d51"}
    };
    // clang-format on
    const auto& colors = palettes[random.bounded(int(std::size(palettes)))];
    QImage image(450, 600, QImage::Format_RGB32);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    QLinearGradient sky(0, 0, 0, 600);
    sky.setColorAt(0, colors[0]);
    sky.setColorAt(.4, colors[1]);
    sky.setColorAt(.61, colors[2]);
    sky.setColorAt(.95, colors[0]);
    sky.setColorAt(1, colors[3]);
    painter.fillRect(image.rect(), sky);

    for (int i = 0; i < 95; ++i)
    {
        painter.setBrush(QColor(255, 255, 255, random.bounded(65, 200)));
        const auto size = random.bounded(2, 5);
        painter.drawEllipse(random.bounded(450), random.bounded(230), size, size);
    }
    const int sun = random.bounded(95, 355);
    const int height = random.bounded(160, 300);
    QRadialGradient glow(sun, height, 155);
    glow.setColorAt(0, QColor(255, 255, 220, 210));
    glow.setColorAt(1, Qt::transparent);
    painter.fillRect(image.rect(), glow);
    painter.setBrush(QColor("#fffce5"));
    const int radius = random.bounded(21, 52);
    painter.drawEllipse(QPoint(sun, height), radius, radius);
    for (int i = 0; i < 33; ++i)
    {
        painter.setBrush(QColor(255, 255, 255, random.bounded(25, 92)));
        painter.drawEllipse(random.bounded(-90, 450), random.bounded(185, 335), random.bounded(25, 180),
                            random.bounded(2, 8));
    }

    for (int layer = 0; layer < 3; ++layer)
    {
        QColor shade(colors[3]);
        shade.setAlpha(85 + layer * 65);
        painter.setBrush(shade);
        QPolygon ridge;
        const int waterline = 361 + layer * 11;
        ridge << QPoint(0, waterline);
        for (int x = 0; x <= 480; x += 30)
        {
            const auto slope = std::abs(x - sun) * (3 + layer) / 12;
            ridge << QPoint(x, waterline - slope - random.bounded(10, 63 - layer * 21));
        }
        ridge << QPoint(480, waterline);
        painter.drawPolygon(ridge);
    }
    for (int i = 0; i < 190; ++i)
    {
        const auto y = random.bounded(384, 575);
        const int spread = (y - 300) / 3;
        painter.setBrush(QColor(255, 251, 207, random.bounded(20, 156)));
        painter.drawEllipse(sun + random.bounded(-spread, spread), y, random.bounded(4, 37), 3);
    }
    // 近岸松林留出水面中央的倒影。
    painter.setBrush(QColor(colors[3]));
    for (int x = -10; x < 465; x += 9)
    {
        const int shore = 620 - std::abs(x - sun) / 2;
        const int top = shore - random.bounded(18, 44) - std::abs(x - sun) / 5;
        painter.drawRect(x, shore, 10, 230);
        for (int branch = 0; branch < 4; ++branch)
        {
            const int y = top + branch * (shore - top) / 5;
            const int width = 7 + 4 * branch;
            QPolygon triangle;
            triangle << QPoint(x, y) << QPoint(x - width, y + (shore - top) / 2)
                     << QPoint(x + width, y + (shore - top) / 2);
            painter.drawPolygon(triangle);
        }
    }
    return image;
}
} // namespace

bool BlurCover(const QSettings& settings, const QString& id)
{
    return settings.value("blurAll", false).toBool() || settings.value("blur/" + id, false).toBool();
}

QImage CoverImage(const QString& directory, const QString& id, bool thumbnail)
{
    const auto path = CoverPath(directory, id);
    auto image = path.isEmpty() ? QImage() : ReadCover(path);
    if (image.isNull())
    {
        image = Landscape(id);
    }
    else
    {
        QSettings settings(directory + "/desktop.ini", QSettings::IniFormat);
        image = CropCover(image, settings.value("crop/" + id).toMap());
        if (BlurCover(settings, id))
        {
            image = image.scaled(7, 9, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                        .scaled(image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        }
    }
    if (thumbnail && image.size().boundedTo(ThumbnailSize) != image.size())
    {
        image = image.scaled(image.size().scaled(ThumbnailSize, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)),
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
    }
    return image;
}

QString CoverKey(const QString& directory, const QString& id, bool thumbnail)
{
    const auto path = CoverPath(directory, id);
    const auto key = path.isEmpty() ? directory + "/placeholder/" + id : path;
    return thumbnail ? key + ":thumb" : key;
}

QPixmap Cover(const QString& directory, const QString& id, bool thumbnail)
{
    const auto key = CoverKey(directory, id, thumbnail);
    QPixmap image;
    if (!QPixmapCache::find(key, &image))
    {
        image = QPixmap::fromImage(CoverImage(directory, id, thumbnail));
        QPixmapCache::insert(key, image);
    }
    return image;
}

namespace
{
QImage ReadCover(QImageReader& reader)
{
    reader.setAutoTransform(true);
    const auto format = reader.format();
    if ((format != "png" && format != "jpeg" && format != "webp") || reader.size().isEmpty())
    {
        return QImage();
    }
    const QSize limit(600, 800);
    if (reader.size().width() > limit.width() || reader.size().height() > limit.height())
    {
        reader.setScaledSize(reader.size().scaled(limit, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    }
    return reader.read();
}
} // namespace

QImage DecodeCover(const std::string& bytes)
{
    QBuffer buffer;
    buffer.setData(QByteArray::fromRawData(bytes.data(), static_cast<qsizetype>(bytes.size())));
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    return ReadCover(reader);
}

std::string CoverPng(const std::string& bytes)
{
    const auto image = DecodeCover(bytes);
    QBuffer buffer;
    if (image.isNull() || !buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
    {
        return {};
    }
    return buffer.data().toStdString();
}

QImage ReadCover(const QString& path)
{
    QImageReader reader(path);
    return ReadCover(reader);
}

QImage CropCover(const QImage& image, const QVariantMap& crop)
{
    if (image.isNull())
    {
        return QImage();
    }
    const auto ratio = crop.value("ratio", "3:4").toString();
    const auto aspect = ratio == "original" ? image.size()
                        : ratio == "16:9"   ? QSize(16, 9)
                        : ratio == "1:1"    ? QSize(1, 1)
                        : ratio == "2:3"    ? QSize(2, 3)
                                            : QSize(3, 4);
    // 偏移以可移动距离的百分比表示，缩放后边缘仍落在原图内。
    const auto zoom = qBound(100, crop.value("zoom", 100).toInt(), 400);
    const auto size =
        (aspect.scaled(image.size(), Qt::KeepAspectRatio) * (100.0 / zoom)).expandedTo(QSize(1, 1));
    const auto offset = [&](const QString& axis, int space)
    {
        return qRound(space * (qBound(0, crop.value(axis, 50).toInt(), 100) / 100.0));
    };
    return image.copy(offset("x", image.width() - size.width()), offset("y", image.height() - size.height()),
                      size.width(), size.height());
}

unsigned CoverGeneration()
{
    return coverGeneration;
}

void ClearArtworkCache()
{
    ++coverGeneration;
    QPixmapCache::clear();
}

void InvalidateCover(const QString& path)
{
    ++coverGeneration;
    QPixmapCache::remove(path);
    QPixmapCache::remove(path + ":thumb");
}

bool SaveCrop(const QString& directory, const QString& id, const QVariantMap& crop)
{
    const auto path = CoverPath(directory, id);
    if (path.isEmpty())
    {
        return false;
    }
    QSettings settings(directory + "/desktop.ini", QSettings::IniFormat);
    if (crop.isEmpty())
    {
        settings.remove("crop/" + id);
    }
    else
    {
        settings.setValue("crop/" + id, crop);
    }
    settings.sync();
    InvalidateCover(path);
    return settings.status() == QSettings::NoError;
}

bool SaveArtwork(const QString& path, const QImage& image)
{
    const QFileInfo target(path);
    if (path.isEmpty() || image.isNull() || !QDir().mkpath(target.absolutePath()))
    {
        return false;
    }
    const QFileInfo folder(target.absolutePath());
    if (folder.isSymLink() || folder.isJunction() || target.isSymLink())
    {
        return false;
    }
    // 只替换档案内的展示副本，写入中断或解码失败保留旧图。
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && image.save(&file, "PNG") && file.commit();
}

bool SaveCover(const QString& directory, const QString& id, const QImage& image, const QVariantMap& crop)
{
    // 从资料页下载的新封面也必须清除旧图的取景参数。
    return SaveArtwork(CoverPath(directory, id), image) && SaveCrop(directory, id, crop);
}

qreal CoverOpacity(const atri::Game& game)
{
    // 安装关联可能指向离线磁盘。任一版本仍有本机程序就正常展示整部作品。
    for (const auto& edition : game.editions)
    {
        for (const auto& installation : edition.installations)
        {
            if (QFileInfo(QString::fromStdString(installation.executable)).isFile())
            {
                return 1.0;
            }
        }
    }
    return 0.5;
}

QPixmap ScaledCover(const QString& directory, const atri::Game& game, const QSize& bounds)
{
    const auto image =
        Cover(directory, QString::fromStdString(game.id), bounds.boundedTo(ThumbnailSize) == bounds)
            .scaled(bounds, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    const auto opacity = CoverOpacity(game);
    if (opacity == 1.0)
    {
        return image;
    }
    // 首页图标和预览使用独立的展示副本，原图和裁剪缓存始终保留原始透明度。
    QPixmap result(image.size());
    result.fill(Qt::transparent);
    QPainter painter(&result);
    painter.setOpacity(opacity);
    painter.drawPixmap(0, 0, image);
    return result;
}

void PaintCover(QPainter& painter, const QRect& rect, const QPixmap& image, qreal opacity, bool fill)
{
    if (rect.isEmpty() || image.isNull())
    {
        return;
    }
    QRect target = rect;
    QRect source = image.rect();
    if (fill)
    {
        source.setSize(rect.size().scaled(image.size(), Qt::KeepAspectRatio));
        source.moveCenter(image.rect().center());
    }
    else
    {
        // 已确认的取景在列表、墙和详情中均完整显示，不再按控件比例二次裁剪。
        target.setSize(image.size().scaled(rect.size(), Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
        target.moveCenter(rect.center());
    }
    painter.save();
    painter.setOpacity(painter.opacity() * opacity);
    QPainterPath crop;
    crop.addRoundedRect(target, 9, 9);
    painter.setClipPath(crop);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawPixmap(target, image, source);
    painter.restore();
}

QIcon BrandIcon()
{
    return QIcon(":/icons/carrot.png");
}

QPixmap GameBackdrop(const QString& directory, const QString& id, const QSettings& settings)
{
    using namespace atri;
    if (BlurCover(settings, id))
    {
        return {};
    }
    const Journal journal(FilePath(directory + "/atri.db"));
    QPixmap backdrop;
    const auto gallery = journal.Gallery(id.toStdString());
    if (const auto* result = std::get_if<Journal::Json>(&gallery))
    {
        for (const auto& shot : result->at("items"))
        {
            if (shot.value("background", false) && shot.contains("id"))
            {
                try
                {
                    backdrop = QPixmap::fromImage(ReadCover(PathText(journal.Picture(shot.at("id")))));
                }
                catch (const Error&)
                {
                    // 不可信路径使用封面回退。
                }
                catch (const std::filesystem::filesystem_error&)
                {
                }
                break;
            }
        }
    }
    return backdrop;
}
