#include "report_image.hpp"
#include "png_rows.h"
#include "ui.hpp"

#include <QDate>
#include <QIODevice>
#include <QPainter>
#include <algorithm>
#include <cstdlib>

using Json = nlohmann::json;

QString ReportDuration(const Json& time)
{
    const auto seconds = time.get<qint64>();
    return QString("%1h %2m %3s").arg(seconds / 3600).arg(seconds / 60 % 60).arg(seconds % 60);
}

namespace
{
constexpr int width = 1440, header = 442, footer = 64, rowHeight = 44;
constexpr int scale = 2;

QImage Card(const Json& stats, int first, int rows, int total)
{
    const auto& ranking = stats.at("ranking");
    const auto top = first == 0 ? header : 0;
    const auto bottom = first + rows == total ? footer : 0;
    QImage image(width, (top + rows * rowHeight + bottom) * scale, QImage::Format_RGB888);
    if (image.isNull())
    {
        return {};
    }
    image.setDevicePixelRatio(scale);
    image.fill(QColor("#f4f8ff"));
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    auto print = [&](int x, int y, int size, const QString& text, const char* color, bool bold = false)
    {
        QFont font("Microsoft YaHei UI");
        font.setPixelSize(size);
        font.setBold(bold);
        p.setFont(font);
        p.setPen(QColor(color));
        p.drawText(x, y, text);
    };

    if (!first)
    {
        QLinearGradient sky(0, 0, 720, 136);
        sky.setColorAt(0, QColor("#163e7e"));
        sky.setColorAt(1, QColor("#167f9c"));
        p.fillRect(0, 0, 720, 136, sky);
        const int year = stats.at("year");
        const auto offset = stats.at("offset_minutes").get<int>();
        const auto zone = QString("UTC%1%2:%3")
                              .arg(offset < 0 ? "-" : "+")
                              .arg(std::abs(offset) / 60, 2, 10, QChar('0'))
                              .arg(std::abs(offset) % 60, 2, 10, QChar('0'));
        print(32, 42, 18, QString("ATRIBOX   /   %1     %2").arg(year).arg(zone), "#bcecff", true);
        print(32, 100, 38, ReportDuration(stats.at("seconds")), "#ffffff", true);
        print(480, 48, 14, Ui("连续游玩", "Best streak", "最長連続日数"), "#bcecff");
        print(480, 100, 36, QString::number(stats.at("streak_days").get<int>()) + " d", "#ffffff", true);
        print(32, 178, 16,
              QString(Ui("%1 天  ·  %2 次  ·  通关 %3 / %4  (%5%)",
                         "Days played  %1    ·    Sessions  %2    ·    Completed  %3 / %4  (%5%)",
                         "%1 日  ·  %2 回  ·  クリア %3 / %4  (%5%)"))
                  .arg(stats.at("days").size())
                  .arg(stats.at("sessions").get<int>())
                  .arg(stats.at("completed").get<int>())
                  .arg(ranking.size())
                  .arg(stats.at("completion_percent").get<double>(), 0, 'f', 1),
              "#193c67", true);
        const QDate start(year, 1, 1);
        int month = 0;
        for (auto day = start; day.year() == year; day = day.addDays(1))
        {
            const int x = 32 + static_cast<int>((start.dayOfWeek() - 1 + start.daysTo(day)) / 7) * 12;
            if (day.month() != month)
            {
                month = day.month();
                print(x, 216, 12, QString::number(month), "#637e9c");
            }
            const auto seconds = stats.at("days").value(day.toString(Qt::ISODate).toStdString(), qint64(0));
            const char* color = seconds >= 7200   ? "#1355b5"
                                : seconds >= 3600 ? "#3184df"
                                : seconds >= 900  ? "#78baf8"
                                : seconds         ? "#b2d9fa"
                                                  : "#dfeaf7";
            p.fillRect(x, 228 + (day.dayOfWeek() - 1) * 12, 10, 10, QColor(color));
        }
        print(32, 340, 13,
              QString(Ui("最长单次  %1    ·    %2 台设备", "Longest session  %1    ·    Devices  %2",
                         "最長プレイ  %1    ·    %2 台"))
                  .arg(ReportDuration(stats.at("longest_seconds")))
                  .arg(stats.at("devices").size()),
              "#496783");
        const auto& storage = stats.at("storage");
        auto mb = [&](const char* key)
        {
            return QString::number(storage.at(key).get<double>() / 1048576.0, 'f', 2);
        };
        print(32, 371, 13,
              QString(Ui("当前快照 %1 MiB    去重后 %2 MiB    截图 %3 MiB",
                         "Snapshots %1 MiB    Unique %2 MiB    Screenshots %3 MiB",
                         "現在のセーブ %1 MiB    重複除外 %2 MiB    画像 %3 MiB"))
                  .arg(mb("snapshot_bytes"), mb("unique_bytes"), mb("screenshot_bytes")),
              "#496783");
        print(32, 419, 20,
              QString(Ui("游玩排行", "Most played", "プレイ時間ランキング")) + "   ·   TOP " +
                  QString::number(total),
              "#193c67", true);
    }
    for (int i = 0; i < rows; ++i)
    {
        const auto& item = ranking.at(first + i);
        const int y = top + 20 + i * rowHeight;
        print(24, y, 14, QString::number(first + i + 1), "#337ed6", true);
        const auto title = QString::fromStdString(item.at("title")).simplified();
        print(78, y, 14, p.fontMetrics().elidedText(title, Qt::ElideRight, 324), "#1a3658", true);
        const auto ratio = item.at("seconds").get<double>() / ranking.at(0).at("seconds").get<double>();
        p.fillRect(78, y + 9, static_cast<int>(320 * ratio), 3, QColor("#60aeef"));
        print(414, y, 13, QString(Ui("%1 次", "%1 sessions", "%1 回")).arg(item.at("sessions").get<int>()),
              "#496783");
        print(536, y, 14, ReportDuration(item.at("seconds")), "#34516f");
    }
    return image;
}

void PNGCBAPI WriteBytes(png_structp png, png_bytep bytes, png_size_t count)
{
    auto* file = static_cast<QIODevice*>(png_get_io_ptr(png));
    const auto size = static_cast<qint64>(count);
    if (file->write(reinterpret_cast<const char*>(bytes), size) != size)
    {
        png_error(png, "PNG write failed");
    }
}

struct Writer
{
    Writer() = default;
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;

    ~Writer()
    {
        png_destroy_write_struct(&png, &info);
    }

    bool Append(QIODevice& output, const QImage& image, png_uint_32 height, png_uint_32 start)
    {
        return info && !image.isNull() &&
               WritePngRows(png, info, &output, WriteBytes, width, height, start,
                            static_cast<png_uint_32>(image.height()), image.constBits(),
                            image.bytesPerLine());
    }
};
} // namespace

QImage ReportPreview(const Json& report)
{
    const auto rows = static_cast<int>(std::min<std::size_t>(report.at("ranking").size(), 10));
    return Card(report, 0, rows, rows);
}

bool WriteReportImage(QIODevice& output, const Json& report)
{
    const auto size = report.at("ranking").size();
    if (size > (PNG_UINT_31_MAX / scale - header - footer) / rowHeight)
    {
        return false;
    }
    // 只绘制当前条带。QPainter 的坐标和峰值内存不随整个排行高度增长。
    Writer writer;
    const int total = static_cast<int>(size);
    const auto height = static_cast<png_uint_32>((header + footer + rowHeight * total) * scale);
    int first = 0;
    do
    {
        const int rows = std::min(24, total - first);
        const auto start = first ? static_cast<png_uint_32>((header + first * rowHeight) * scale) : 0;
        if (!writer.Append(output, Card(report, first, rows, total), height, start))
        {
            return false;
        }
        first += rows;
    } while (first < total);
    return true;
}
