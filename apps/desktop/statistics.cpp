#include "application/statistics.hpp"
#include "library_window.hpp"
#include "report_image.hpp"
#include "ui.hpp"

#include <QDateTime>
#include <QDialog>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSpinBox>
#include <QTabWidget>
#include <QTextDocument>
#include <QVBoxLayout>

using namespace atri;
using Json = nlohmann::json;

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
        const auto id = QString::fromStdString(game.id);
        const auto title = QString::fromStdString(game.title);
        auto* row = new QListWidgetItem(title + "  ·  " + id.left(8), &exclude);
        row->setToolTip(Qt::convertFromPlainText(title + "\n" + id));
        row->setCheckState(Qt::Unchecked);
        row->setData(Qt::UserRole, id);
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
            path = QFileDialog::getSaveFileName(&dialog, format, "ATRIBOX-" + year.text() + "." + format,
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
            preview->setPixmap(QPixmap::fromImage(ReportPreview(report)));
            preview->adjustSize();
            QString lines = QString(Ui("完整排行", "All games", "全作品の順位")) + "\n";
            for (const auto& game : report.at("ranking"))
            {
                lines += QString::fromStdString(game.at("title")) + "    " +
                         QString(Ui("%1 次", "%1 sessions", "%1 回")).arg(game.at("sessions").get<int>()) +
                         "    " + ReportDuration(game.at("seconds")) + "\n";
            }
            lines += "\n";
            auto section = [&](const char* key, const char* label)
            {
                lines += QString(label) + "\n";
                for (const auto& [name, time] : report.at(key).items())
                {
                    lines += QString::fromStdString(name) + "    " + ReportDuration(time) + "\n";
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
            ok = WriteReportImage(output, report);
        }
        else if (ok)
        {
            const auto bytes = QByteArray::fromStdString(FormatReport(report, format.toStdString()));
            ok = output.write(bytes) == bytes.size();
        }
        if (!ok || !output.commit())
        {
            QMessageBox::warning(&dialog, brandName, output.errorString());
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
