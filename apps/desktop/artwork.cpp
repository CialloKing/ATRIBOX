#include "artwork.hpp"

#include <QBuffer>
#include <QDir>
#include <QImageReader>
#include <QPainter>
#include <QPainterPath>
#include <QPixmapCache>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QUuid>

namespace
{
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

// 仅在可见时绘制，颜色和地形由作品身份决定，重命名或切换排序不会改变封面。
QPixmap Landscape(const QString& id)
{
    QRandomGenerator random(static_cast<quint32>(qHash(id, 0)));
    static constexpr const char* palettes[][4] =
    {
        {"#164d9b", "#70cbee", "#ffe9cb", "#16345e"},
        {"#573b90", "#ed859e", "#ffe5a6", "#382d65"},
        {"#152656", "#507eca", "#f8b8b6", "#142346"},
        {"#167486", "#89dccc", "#fff8cf", "#14475a"},
        {"#362e78", "#937dd5", "#ffd4cd", "#281b54"},
        {"#ad495c", "#ffad75", "#ffedb7", "#512d51"}
    };
    const auto& colors = palettes[random.bounded(int(std::size(palettes)))];
    QPixmap image(450, 600);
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

QPixmap Cover(const QString& directory, const QString& id)
{
    const auto path = CoverPath(directory, id);
    if (path.isEmpty())
    {
        return Landscape(id);
    }
    QPixmap image;
    if (!QPixmapCache::find(path, &image))
    {
        image = QPixmap::fromImage(QImageReader(path, "png").read());
        if (image.isNull())
        {
            image = Landscape(id);
        }
        QPixmapCache::insert(path, image);
    }
    return image;
}

namespace
{
QImage ReadCover(QImageReader& reader)
{
    reader.setAutoTransform(true);
    const auto format = reader.format();
    if ((format != "png" && format != "jpeg" && format != "webp") || !reader.size().isValid())
    {
        return QImage();
    }
    const QSize limit(600, 800);
    if (reader.size().width() > limit.width() || reader.size().height() > limit.height())
    {
        reader.setScaledSize(reader.size().scaled(limit, Qt::KeepAspectRatio));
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

bool SaveCover(const QString& directory, const QString& id, const QString& source)
{
    if (QFileInfo(CoverPath(directory, id)) == QFileInfo(source))
    {
        return false;
    }
    QImageReader reader(source);
    return SaveCover(directory, id, ReadCover(reader));
}

bool SaveCover(const QString& directory, const QString& id, const QImage& image)
{
    const auto path = CoverPath(directory, id);
    const QDir profile(directory);
    if (path.isEmpty() || image.isNull() || !profile.mkpath("covers"))
    {
        return false;
    }
    const QFileInfo target(path);
    const QFileInfo folder(target.absolutePath());
    if (folder.isSymLink() || folder.isJunction() || target.isSymLink())
    {
        return false;
    }
    // 只替换档案内的展示副本，写入中断或解码失败保留旧封面。
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || !image.save(&file, "PNG") || !file.commit())
    {
        return false;
    }
    QPixmapCache::remove(path);
    return true;
}

void PaintCover(QPainter& painter, const QRect& rect, const QPixmap& image)
{
    painter.save();
    QPainterPath crop;
    crop.addRoundedRect(rect, 9, 9);
    painter.setClipPath(crop);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto scaled = rect.size().scaled(image.size(), Qt::KeepAspectRatio);
    QRect source(QPoint(), scaled);
    source.moveCenter(image.rect().center());
    painter.drawPixmap(rect, image, source);
    painter.restore();
}

QIcon BrandIcon()
{
    QPixmap mark(128, 128);
    mark.fill(Qt::transparent);
    QPainter painter(&mark);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    QLinearGradient blue(0, 0, 90, 128);
    blue.setColorAt(0, QColor("#5bbcff"));
    blue.setColorAt(1, QColor("#276ee7"));
    painter.setBrush(blue);
    painter.drawRoundedRect(mark.rect(), 33, 33);
    QPainterPath book;
    book.moveTo(20, 39);
    book.quadTo(42, 35, 60, 49);
    book.lineTo(60, 100);
    book.quadTo(42, 86, 20, 90);
    book.closeSubpath();
    painter.fillPath(book, Qt::white);
    painter.translate(128, 0);
    painter.scale(-1, 1);
    painter.fillPath(book, QColor("#cfedff"));
    return QIcon(mark);
}
