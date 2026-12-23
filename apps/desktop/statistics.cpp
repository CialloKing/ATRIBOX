#include "application/statistics.hpp"
#include "async.hpp"
#include "library_window.hpp"
#include "report_image.hpp"
#include "ui.hpp"

#include <QCalendarWidget>
#include <QDateTime>
#include <QDialog>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace atri;
using Json = nlohmann::json;

namespace
{
void ShowStorage(QTableWidget& table, const Json& report)
{
    table.setRowCount(0);
    auto add = [&](const QString& title, const Json& row)
    {
        const int index = table.rowCount();
        table.insertRow(index);
        table.setItem(index, 0, new QTableWidgetItem(title));
        int column = 1;
        for (const auto* key : {"game_bytes", "snapshot_bytes", "unique_bytes", "screenshot_bytes"})
        {
            const auto& bytes = row.at(key);
            auto* cell =
                new QTableWidgetItem(bytes.is_null() ? QString(Ui("未知", "Unknown", "不明"))
                                                     : QLocale().formattedDataSize(bytes.get<qint64>()));
            cell->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            table.setItem(index, column++, cell);
        }
    };
    add(Ui("筛选合计", "Filtered total", "絞り込み合計"), report);
    for (const auto& [id, row] : report.at("games").items())
    {
        add(QString::fromStdString(row.at("title")) + "  ·  " + QString::fromStdString(id).left(8), row);
    }
}

void ShowTransfers(QTreeWidget& table, const Json& report)
{
    auto row = [](const QString& title, const Json& flow)
    {
        const QLocale locale;
        auto* item = new QTreeWidgetItem;
        item->setText(0, title);
        int column = 1;
        for (const auto* key : {"measured_upload_bytes", "measured_download_bytes"})
        {
            const auto bytes = flow.at(key).get<qint64>();
            const auto known = flow.at("operations") != flow.at("unmeasured");
            item->setText(column,
                          known ? locale.formattedDataSize(bytes) : QString(Ui("未知", "Unknown", "不明")));
            if (known)
            {
                item->setToolTip(column, locale.toString(bytes) + " B");
            }
            ++column;
        }
        for (const auto* key : {"operations", "failures", "retries", "unmeasured"})
        {
            item->setText(column++, locale.toString(flow.at(key).get<qint64>()));
        }
        for (int i = 1; i < column; ++i)
        {
            item->setTextAlignment(i, Qt::AlignRight | Qt::AlignVCenter);
        }
        return item;
    };
    if (report.at("targets").empty())
    {
        table.addTopLevelItem(row(Ui("没有传输记录", "No transfers", "転送履歴なし"), report));
        return;
    }
    table.addTopLevelItem(row(Ui("筛选合计", "Filtered total", "絞り込み合計"), report));
    for (const auto& [name, flow] : report.at("targets").items())
    {
        auto* target = row(QString::fromStdString(name), flow);
        table.addTopLevelItem(target);
        const auto& days = flow.at("days");
        for (auto day = days.rbegin(); day != days.rend(); ++day)
        {
            target->addChild(row(QString::fromStdString(day.key()), *day));
        }
        target->setExpanded(report.at("targets").size() == 1);
    }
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
    year.setKeyboardTracking(false);
    offset.setKeyboardTracking(false);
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
    QWidget calendarPage;
    auto* calendarLayout = new QVBoxLayout(&calendarPage);
    QCalendarWidget calendar;
    calendar.setLocale(QLocale(Ui("zh_CN", "en_US", "ja_JP")));
    calendar.setFirstDayOfWeek(Qt::Monday);
    calendar.setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
    calendarLayout->addWidget(&calendar);
    QLabel dayTotal;
    dayTotal.setTextFormat(Qt::PlainText);
    dayTotal.setAlignment(Qt::AlignCenter);
    calendarLayout->addWidget(&dayTotal);
    tabs.addTab(&calendarPage, Ui("日历", "Calendar", "カレンダー"));
    Json daily;
    const auto showDay = [&]
    {
        const auto date = calendar.selectedDate().toString(Qt::ISODate);
        const auto it = daily.find(date.toStdString());
        dayTotal.setText(date + "    " +
                         (it == daily.end() ? QString(Ui("没有游玩记录", "No playtime", "プレイ記録なし"))
                                            : ReportDuration(*it)));
    };
    connect(&calendar, &QCalendarWidget::selectionChanged, &calendarPage, showDay);
    QPlainTextEdit details;
    details.setReadOnly(true);
    tabs.addTab(&details, Ui("分布与明细", "Breakdown", "内訳"));
    QWidget storagePage;
    auto* storageLayout = new QVBoxLayout(&storagePage);
    QPushButton scan(Ui("扫描安装目录并统计本体", "Scan installed game files", "インストール先を集計"));
    storageLayout->addWidget(&scan);
    QTableWidget usage;
    usage.setColumnCount(5);
    usage.setHorizontalHeaderLabels(
        QStringList() << Ui("当前作品", "Game", "作品") << Ui("本体", "Game files", "本体")
                      << Ui("存档", "Saves", "セーブ") << Ui("存档去重", "Unique saves", "セーブ重複除外")
                      << Ui("截图", "Screenshots", "スクリーンショット"));
    usage.setEditTriggers(QAbstractItemView::NoEditTriggers);
    usage.verticalHeader()->hide();
    usage.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    usage.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    storageLayout->addWidget(&usage);
    auto* note = new QLabel(Ui("显示当前占用。扫描会跳过存档和私密设置，目录重叠或不可读时本体大小未知。",
                               "Current sizes. Scans skip saves and private settings. Shared or unreadable "
                               "folders have unknown size.",
                               "現在の使用量です。セーブと個人設定はスキャン対象外です。共有または読めないフ"
                               "ォルダーは不明と表示します。"));
    note->setWordWrap(true);
    storageLayout->addWidget(note);
    tabs.addTab(&storagePage, Ui("本机存储", "Local storage", "ローカル容量"));
    QWidget transfersPage;
    auto* transfersLayout = new QVBoxLayout(&transfersPage);
    QTreeWidget transfers;
    transfers.setObjectName("transferHistory");
    transfers.setHeaderLabels(
        QStringList() << Ui("同步目标 / 日期", "Target / date", "同期先 / 日付")
                      << Ui("已测上传", "Uploaded", "送信量") << Ui("已测下载", "Downloaded", "受信量")
                      << Ui("操作", "Runs", "操作") << Ui("失败", "Failed", "失敗")
                      << Ui("重试", "Retries", "再試行") << Ui("未计量", "Unmeasured", "未計測"));
    transfers.header()->setStretchLastSection(false);
    transfers.header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    transfers.header()->setSectionResizeMode(0, QHeaderView::Stretch);
    transfersLayout->addWidget(&transfers);
    auto* legend =
        new QLabel(Ui("按完成日期统计，展开目标查看每日记录。流量含校验回读，仅汇总实测字节。Git "
                      "流量未知。涉及隐藏或排除作品的整次操作不显示。",
                      "Expand a target for daily totals. Measured bytes include verification reads. Git "
                      "traffic is unknown. Runs involving hidden or excluded games are omitted.",
                      "同期先を展開すると完了日別に表示します。実測値には検証の読み取りを含みます。Git "
                      "の転送量は不明です。非表示・除外作品を含む操作は表示しません。"));
    legend->setWordWrap(true);
    transfersLayout->addWidget(legend);
    tabs.addTab(&transfersPage, Ui("同步流量", "Transfers", "転送量"));
    auto selection = [&]
    {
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
        return query;
    };
    int generation = 0;
    auto loadStorage = [&](bool measure)
    {
        const auto current = ++generation;
        usage.setRowCount(0);
        scan.setEnabled(false);
        RunAsync(
            storagePage,
            [file = library_.File(), query = selection(), measure]
            {
                return StorageReport(Library(file), query, measure);
            },
            [&, current](const Result<Json>& result)
            {
                if (current != generation)
                {
                    return;
                }
                scan.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    Report(*error);
                    return;
                }
                ShowStorage(usage, std::get<Json>(result));
            });
    };
    connect(&scan, &QPushButton::clicked, &dialog,
            [&]
            {
                loadStorage(true);
            });
    auto refreshStorage = [&]
    {
        if (tabs.currentWidget() == &storagePage)
        {
            loadStorage(false);
        }
    };
    connect(&tabs, &QTabWidget::currentChanged, &dialog, refreshStorage);
    connect(&exclude, &QListWidget::itemChanged, &dialog, refreshStorage);
    auto refreshTransfers = [&]
    {
        if (tabs.currentWidget() != &transfersPage)
        {
            return;
        }
        transfers.clear();
        const auto result = TransferReport(library_, selection());
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        ShowTransfers(transfers, std::get<Json>(result));
    };
    connect(&tabs, &QTabWidget::currentChanged, &dialog, refreshTransfers);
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
        const auto query = selection();
        // 文件选择期间可能有其他入口隐藏作品。导出前重新读取，所有格式使用同一次过滤。
        auto result = Statistics(library_, query);
        if (auto* error = std::get_if<Error>(&result))
        {
            preview->clear();
            daily.clear();
            dayTotal.clear();
            calendar.setDateTextFormat(QDate(), QTextCharFormat());
            details.clear();
            Report(*error);
            return;
        }
        const auto& report = std::get<Json>(result);
        if (format.isEmpty())
        {
            preview->setPixmap(QPixmap::fromImage(ReportPreview(report)));
            preview->adjustSize();
            // 日历和热力图共用本次过滤后的逐日合计，浏览日期不再查询整个游戏库。
            daily = report.at("days");
            const QSignalBlocker guard(calendar);
            calendar.setDateTextFormat(QDate(), QTextCharFormat());
            calendar.setDateRange(QDate(query.year, 1, 1), QDate(query.year, 12, 31));
            for (const auto& [date, value] : daily.items())
            {
                const auto seconds = value.get<qint64>();
                QTextCharFormat cell;
                cell.setBackground(ReportDayColor(seconds));
                cell.setForeground(QColor(seconds >= 3600 ? "#ffffff" : "#102e50"));
                cell.setFontWeight(QFont::Bold);
                calendar.setDateTextFormat(QDate::fromString(QString::fromStdString(date), Qt::ISODate),
                                           cell);
            }
            showDay();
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
        refreshTransfers();
    };
    connect(&year, &QSpinBox::valueChanged, &dialog, refresh);
    connect(&offset, &QSpinBox::valueChanged, &dialog, refresh);
    connect(&exclude, &QListWidget::itemChanged, &dialog, refresh);
    auto* reload = new QPushButton(Ui("刷新", "Refresh", "更新"));
    tools->addWidget(reload);
    connect(reload, &QPushButton::clicked, &dialog, refresh);
    connect(reload, &QPushButton::clicked, &dialog, refreshStorage);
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
