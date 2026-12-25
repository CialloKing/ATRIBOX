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
#include <QMenu>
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

QWidget* LibraryWindow::StatisticsPage()
{
    const auto library = library_.List();
    if (const auto* error = std::get_if<Error>(&library))
    {
        Report(*error);
        return nullptr;
    }
    struct Controls final : QWidget
    {
        QSpinBox year, offset;
        QListWidget exclude;
        QTabWidget tabs;
        QScrollArea scroll;
        QWidget calendarPage;
        QCalendarWidget calendar;
        QLabel dayTotal;
        Json daily;
        QPlainTextEdit details;
        QWidget storagePage;
        QPushButton scan;
        QTableWidget usage;
        QWidget transfersPage;
        QTreeWidget transfers;
        QLabel* preview = nullptr;
        int generation = 0;
    };
    auto& dialog = *new Controls;
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("年度统计", "Annual report", "年間統計"));
    dialog.setObjectName("statisticsPage");
    auto* box = new QVBoxLayout(&dialog);
    auto* tools = new QHBoxLayout;
    dialog.year.setKeyboardTracking(false);
    dialog.offset.setKeyboardTracking(false);
    dialog.year.setRange(1000, 9998);
    dialog.year.setValue(QDate::currentDate().year());
    dialog.offset.setRange(-720, 840);
    dialog.offset.setSuffix(" min");
    dialog.offset.setSingleStep(15);
    dialog.offset.setValue(
        settings_.value("offset", QDateTime::currentDateTime().offsetFromUtc() / 60).toInt());
    tools->addWidget(&dialog.year);
    tools->addWidget(new QLabel("UTC"));
    tools->addWidget(&dialog.offset);
    tools->addStretch();
    box->addLayout(tools);
    auto* body = new QHBoxLayout;
    box->addLayout(body, 1);
    auto* panel = new QVBoxLayout;
    panel->addWidget(new QLabel(Ui("排除作品", "Exclude games", "作品を除外")));
    dialog.exclude.setMaximumWidth(210);
    for (const auto& game : std::get<Games>(library))
    {
        const auto id = QString::fromStdString(game.id);
        const auto title = QString::fromStdString(game.title);
        auto* row = new QListWidgetItem(title + "  ·  " + id.left(8), &dialog.exclude);
        row->setToolTip(Qt::convertFromPlainText(title + "\n" + id));
        row->setCheckState(Qt::Unchecked);
        row->setData(Qt::UserRole, id);
    }
    panel->addWidget(&dialog.exclude);
    body->addLayout(panel);
    body->addWidget(&dialog.tabs, 1);
    dialog.preview = new QLabel;
    dialog.scroll.setWidget(dialog.preview);
    dialog.scroll.setAlignment(Qt::AlignHCenter);
    dialog.tabs.addTab(&dialog.scroll, Ui("概览", "Overview", "概要"));
    auto* calendarLayout = new QVBoxLayout(&dialog.calendarPage);
    dialog.calendar.setLocale(QLocale(Ui("zh_CN", "en_US", "ja_JP")));
    dialog.calendar.setFirstDayOfWeek(Qt::Monday);
    dialog.calendar.setVerticalHeaderFormat(QCalendarWidget::NoVerticalHeader);
    calendarLayout->addWidget(&dialog.calendar);
    dialog.dayTotal.setTextFormat(Qt::PlainText);
    dialog.dayTotal.setAlignment(Qt::AlignCenter);
    calendarLayout->addWidget(&dialog.dayTotal);
    dialog.tabs.addTab(&dialog.calendarPage, Ui("日历", "Calendar", "カレンダー"));
    const auto showDay = [&dialog]
    {
        const auto date = dialog.calendar.selectedDate().toString(Qt::ISODate);
        const auto it = dialog.daily.find(date.toStdString());
        dialog.dayTotal.setText(date + "    " +
                                (it == dialog.daily.end()
                                     ? QString(Ui("没有游玩记录", "No playtime", "プレイ記録なし"))
                                     : ReportDuration(*it)));
    };
    connect(&dialog.calendar, &QCalendarWidget::selectionChanged, &dialog.calendarPage, showDay);
    dialog.details.setReadOnly(true);
    dialog.tabs.addTab(&dialog.details, Ui("分布与明细", "Breakdown", "内訳"));
    auto* storageLayout = new QVBoxLayout(&dialog.storagePage);
    dialog.scan.setText(Ui("扫描安装目录并统计本体", "Scan installed game files", "インストール先を集計"));
    storageLayout->addWidget(&dialog.scan);
    dialog.usage.setColumnCount(5);
    dialog.usage.setHorizontalHeaderLabels(
        QStringList() << Ui("当前作品", "Game", "作品") << Ui("本体", "Game files", "本体")
                      << Ui("存档", "Saves", "セーブ") << Ui("存档去重", "Unique saves", "セーブ重複除外")
                      << Ui("截图", "Screenshots", "スクリーンショット"));
    dialog.usage.setEditTriggers(QAbstractItemView::NoEditTriggers);
    dialog.usage.verticalHeader()->hide();
    dialog.usage.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    dialog.usage.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    storageLayout->addWidget(&dialog.usage);
    auto* note = new QLabel(Ui("显示当前占用。扫描会跳过存档和私密设置，目录重叠或不可读时本体大小未知。",
                               "Current sizes. Scans skip saves and private settings. Shared or unreadable "
                               "folders have unknown size.",
                               "現在の使用量です。セーブと個人設定はスキャン対象外です。共有または読めないフ"
                               "ォルダーは不明と表示します。"));
    note->setWordWrap(true);
    storageLayout->addWidget(note);
    dialog.tabs.addTab(&dialog.storagePage, Ui("本机存储", "Local storage", "ローカル容量"));
    auto* transfersLayout = new QVBoxLayout(&dialog.transfersPage);
    dialog.transfers.setObjectName("transferHistory");
    dialog.transfers.setHeaderLabels(
        QStringList() << Ui("同步目标 / 日期", "Target / date", "同期先 / 日付")
                      << Ui("已测上传", "Uploaded", "送信量") << Ui("已测下载", "Downloaded", "受信量")
                      << Ui("操作", "Runs", "操作") << Ui("失败", "Failed", "失敗")
                      << Ui("重试", "Retries", "再試行") << Ui("未计量", "Unmeasured", "未計測"));
    dialog.transfers.header()->setStretchLastSection(false);
    dialog.transfers.header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    dialog.transfers.header()->setSectionResizeMode(0, QHeaderView::Stretch);
    transfersLayout->addWidget(&dialog.transfers);
    auto* legend =
        new QLabel(Ui("按完成日期统计，展开目标查看每日记录。流量含校验回读，仅汇总实测字节。Git "
                      "流量未知。涉及隐藏或排除作品的整次操作不显示。",
                      "Expand a target for daily totals. Measured bytes include verification reads. Git "
                      "traffic is unknown. Runs involving hidden or excluded games are omitted.",
                      "同期先を展開すると完了日別に表示します。実測値には検証の読み取りを含みます。Git "
                      "の転送量は不明です。非表示・除外作品を含む操作は表示しません。"));
    legend->setWordWrap(true);
    transfersLayout->addWidget(legend);
    dialog.tabs.addTab(&dialog.transfersPage, Ui("同步流量", "Transfers", "転送量"));
    auto selection = [&dialog]
    {
        YearFilter query;
        query.year = dialog.year.value();
        query.offsetMinutes = dialog.offset.value();
        for (int i = 0; i < dialog.exclude.count(); ++i)
        {
            if (dialog.exclude.item(i)->checkState() == Qt::Checked)
            {
                query.exclude.push_back(dialog.exclude.item(i)->data(Qt::UserRole).toString().toStdString());
            }
        }
        return query;
    };

    auto loadStorage = [this, &dialog, selection](bool measure)
    {
        const auto current = ++dialog.generation;
        dialog.usage.setRowCount(0);
        dialog.scan.setEnabled(false);
        RunAsync(
            dialog.storagePage,
            [file = library_.File(), query = selection(), measure]
            {
                return StorageReport(Library(file), query, measure);
            },
            [this, &dialog, current](const Result<Json>& result)
            {
                if (current != dialog.generation)
                {
                    return;
                }
                dialog.scan.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    Report(*error);
                    return;
                }
                ShowStorage(dialog.usage, std::get<Json>(result));
            });
    };
    connect(&dialog.scan, &QPushButton::clicked, &dialog,
            [loadStorage]
            {
                loadStorage(true);
            });
    auto refreshStorage = [&dialog, loadStorage]
    {
        if (dialog.tabs.currentWidget() == &dialog.storagePage)
        {
            loadStorage(false);
        }
    };
    connect(&dialog.tabs, &QTabWidget::currentChanged, &dialog, refreshStorage);
    connect(&dialog.exclude, &QListWidget::itemChanged, &dialog, refreshStorage);
    auto refreshTransfers = [this, &dialog, selection]
    {
        if (dialog.tabs.currentWidget() != &dialog.transfersPage)
        {
            return;
        }
        dialog.transfers.clear();
        const auto result = TransferReport(library_, selection());
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        ShowTransfers(dialog.transfers, std::get<Json>(result));
    };
    connect(&dialog.tabs, &QTabWidget::currentChanged, &dialog, refreshTransfers);
    auto render = [this, &dialog, selection, showDay](const QString& format = QString())
    {
        QString path;
        if (!format.isEmpty())
        {
            path =
                QFileDialog::getSaveFileName(&dialog, format, "ATRIBOX-" + dialog.year.text() + "." + format,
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
            dialog.preview->clear();
            dialog.daily.clear();
            dialog.dayTotal.clear();
            dialog.calendar.setDateTextFormat(QDate(), QTextCharFormat());
            dialog.details.clear();
            Report(*error);
            return;
        }
        const auto& report = std::get<Json>(result);
        if (format.isEmpty())
        {
            dialog.preview->setPixmap(QPixmap::fromImage(ReportPreview(report)));
            dialog.preview->adjustSize();
            // 日历和热力图共用本次过滤后的逐日合计，浏览日期不再查询整个游戏库。
            dialog.daily = report.at("days");
            const QSignalBlocker guard(dialog.calendar);
            dialog.calendar.setDateTextFormat(QDate(), QTextCharFormat());
            dialog.calendar.setDateRange(QDate(query.year, 1, 1), QDate(query.year, 12, 31));
            for (const auto& [date, value] : dialog.daily.items())
            {
                const auto seconds = value.get<qint64>();
                QTextCharFormat cell;
                cell.setBackground(ReportDayColor(seconds));
                cell.setForeground(QColor(seconds >= 3600 ? "#ffffff" : "#102e50"));
                cell.setFontWeight(QFont::Bold);
                dialog.calendar.setDateTextFormat(
                    QDate::fromString(QString::fromStdString(date), Qt::ISODate), cell);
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
            dialog.details.setPlainText(lines);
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
    const auto refresh = [render, refreshTransfers]
    {
        render();
        refreshTransfers();
    };
    connect(&dialog.year, &QSpinBox::valueChanged, &dialog, refresh);
    connect(&dialog.offset, &QSpinBox::valueChanged, &dialog, refresh);
    connect(&dialog.exclude, &QListWidget::itemChanged, &dialog, refresh);
    auto* reload = new QPushButton(Ui("刷新", "Refresh", "更新"));
    tools->addWidget(reload);
    connect(reload, &QPushButton::clicked, &dialog, refresh);
    connect(reload, &QPushButton::clicked, &dialog, refreshStorage);
    auto* save = new QPushButton(Ui("导出", "Export", "出力"));
    auto* menu = new QMenu(save);
    save->setMenu(menu);
    tools->addWidget(save);
    const QStringList formats = QStringList() << "png" << "html" << "json" << "csv";
    for (const auto& format : formats)
    {
        connect(menu->addAction(format.toUpper()), &QAction::triggered, &dialog,
                [render, format]
                {
                    render(format);
                });
    }
    render();
    connect(&dialog.offset, &QSpinBox::valueChanged, &dialog,
            [this](int value)
            {
                settings_.setValue("offset", value);
            });
    return &dialog;
}
