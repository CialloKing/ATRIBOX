#include "application/statistics.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QDateTime>
#include <QDialog>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QVBoxLayout>

namespace
{
using namespace atri;
using Json = nlohmann::json;

QString Duration(const Json& time)
{
    const auto seconds = time.get<qint64>();
    return QString("%1h %2m %3s").arg(seconds / 3600).arg(seconds / 60 % 60).arg(seconds % 60);
}

QImage Card(const Json& stats)
{
    const auto& ranking = stats.at("ranking");
    const auto rows = static_cast<int>(std::min<std::size_t>(ranking.size(), 250));
    QImage image(1440, (506 + rows * 44) * 2, QImage::Format_RGB32);
    image.setDevicePixelRatio(2);
    image.fill(QColor("#f4f8ff"));
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    QLinearGradient sky(0, 0, 720, 136);
    sky.setColorAt(0, QColor("#163e7e"));
    sky.setColorAt(1, QColor("#167f9c"));
    p.fillRect(0, 0, 720, 136, sky);
    auto print = [&](int x, int y, int size, const QString& text, const char* color, bool bold = false)
    {
        QFont font("Microsoft YaHei UI");
        font.setPixelSize(size);
        font.setBold(bold);
        p.setFont(font);
        p.setPen(QColor(color));
        p.drawText(x, y, text);
    };
    const int year = stats.at("year");
    print(32, 42, 18, QString("AtriBox   /   %1").arg(year), "#bcecff", true);
    print(32, 100, 38, Duration(stats.at("seconds")), "#ffffff", true);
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
              .arg(Duration(stats.at("longest_seconds")))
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
              QString::number(rows),
          "#193c67", true);
    for (int i = 0; i < rows; ++i)
    {
        const auto& item = ranking.at(i);
        const int y = 462 + i * 44;
        print(32, y, 15, QString::number(i + 1), "#337ed6", true);
        const auto title = QString::fromStdString(item.at("title")).simplified();
        print(78, y, 15, p.fontMetrics().elidedText(title, Qt::ElideRight, 420), "#1a3658", true);
        const auto ratio = item.at("seconds").get<double>() / ranking.at(0).at("seconds").get<double>();
        p.fillRect(78, y + 9, static_cast<int>(410 * ratio), 3, QColor("#60aeef"));
        print(532, y, 14, Duration(item.at("seconds")), "#34516f");
    }
    return image;
}
} // namespace

void LibraryWindow::ShowStatistics()
{
    const auto library = library_.List();
    if (const auto* error = std::get_if<Error>(&library))
    {
        Report(*error);
        return;
    }
    QDialog dialog(this);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("年度统计", "Annual report", "年間統計"));
    dialog.resize(1035, 765);
    auto* box = new QVBoxLayout(&dialog);
    auto* tools = new QHBoxLayout;
    QSpinBox year, offset;
    year.setRange(1000, 9998);
    year.setValue(QDate::currentDate().year());
    offset.setRange(-720, 840);
    offset.setSuffix(" min");
    offset.setSingleStep(15);
    offset.setValue(settings_.value("offset", QDateTime::currentDateTime().offsetFromUtc() / 60).toInt());
    tools->addWidget(&year);
    tools->addWidget(new QLabel("UTC"));
    tools->addWidget(&offset);
    tools->addStretch();
    box->addLayout(tools);
    auto* body = new QHBoxLayout;
    box->addLayout(body, 1);
    auto* panel = new QVBoxLayout;
    panel->addWidget(new QLabel(Ui("排除作品", "Exclude games", "作品を除外")));
    QListWidget exclude;
    exclude.setMaximumWidth(210);
    for (const auto& game : std::get<Games>(library))
    {
        auto* row = new QListWidgetItem(QString::fromStdString(game.title), &exclude);
        row->setCheckState(Qt::Unchecked);
        row->setData(Qt::UserRole, QString::fromStdString(game.id));
    }
    panel->addWidget(&exclude);
    body->addLayout(panel);
    QTabWidget tabs;
    body->addWidget(&tabs, 1);
    QScrollArea scroll;
    auto* preview = new QLabel;
    scroll.setWidget(preview);
    scroll.setAlignment(Qt::AlignHCenter);
    tabs.addTab(&scroll, Ui("概览", "Overview", "概要"));
    QPlainTextEdit details;
    details.setReadOnly(true);
    tabs.addTab(&details, Ui("分布与明细", "Breakdown", "内訳"));
    auto render = [&](const QString& format = QString())
    {
        QString path;
        if (!format.isEmpty())
        {
            path = QFileDialog::getSaveFileName(&dialog, format, "AtriBox-" + year.text() + "." + format,
                                                format + " (*." + format + ")");
            if (path.isEmpty())
            {
                return;
            }
        }
        YearFilter query;
        query.year = year.value();
        query.offsetMinutes = offset.value();
        for (int i = 0; i < exclude.count(); ++i)
        {
            if (exclude.item(i)->checkState() == Qt::Checked)
            {
                query.exclude.push_back(exclude.item(i)->data(Qt::UserRole).toString().toStdString());
            }
        }
        // 文件选择期间可能有其他入口隐藏作品。导出前重新读取，所有格式使用同一次过滤。
        auto result = Statistics(library_, query);
        if (auto* error = std::get_if<Error>(&result))
        {
            preview->clear();
            details.clear();
            Report(*error);
            return;
        }
        const auto& report = std::get<Json>(result);
        if (format.isEmpty())
        {
            preview->setPixmap(QPixmap::fromImage(Card(report)));
            preview->adjustSize();
            QString lines;
            auto section = [&](const char* key, const char* label)
            {
                lines += QString(label) + "\n";
                for (const auto& [name, time] : report.at(key).items())
                {
                    lines += QString::fromStdString(name) + "    " + Duration(time) + "\n";
                }
                lines += "\n";
            };
            section("devices", Ui("设备", "Devices", "デバイス"));
            section("developers", Ui("厂商", "Developers", "メーカー"));
            section("tags", Ui("标签", "Tags", "タグ"));
            section("months", Ui("月份", "Months", "月別"));
            section("weeks", Ui("周一开始", "Weeks from Monday", "週別・月曜始まり"));
            section("days", Ui("日期", "Days", "日別"));
            details.setPlainText(lines);
            return;
        }
        QSaveFile output(path);
        bool ok = output.open(QIODevice::WriteOnly);
        if (ok && format == "png")
        {
            ok = Card(report).save(&output, "PNG");
        }
        else if (ok)
        {
            const auto bytes = QByteArray::fromStdString(FormatReport(report, format.toStdString()));
            ok = output.write(bytes) == bytes.size();
        }
        if (!ok || !output.commit())
        {
            QMessageBox::warning(&dialog, "AtriBox", output.errorString());
        }
    };
    const auto refresh = [&]
    {
        render();
    };
    connect(&year, &QSpinBox::editingFinished, &dialog, refresh);
    connect(&offset, &QSpinBox::editingFinished, &dialog, refresh);
    connect(&exclude, &QListWidget::itemChanged, &dialog, refresh);
    const QStringList formats = QStringList() << "png" << "html" << "json" << "csv";
    for (const auto& format : formats)
    {
        auto* save = new QPushButton(format.toUpper());
        tools->addWidget(save);
        connect(save, &QPushButton::clicked, &dialog,
                [&, format]
                {
                    render(format);
                });
    }
    render();
    dialog.exec();
    settings_.setValue("offset", offset.value());
}
