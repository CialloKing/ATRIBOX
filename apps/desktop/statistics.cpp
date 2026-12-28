#include "application/statistics.hpp"
#include "async.hpp"
#include "components/widgets.hpp"
#include "game_list.hpp"
#include "library_window.hpp"
#include "report_image.hpp"
#include "reports.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QFileDialog>
#include <QFormLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPainter>
#include <QProgressBar>
#include <QSaveFile>
#include <QSettings>
#include <QTimeZone>
#include <QVBoxLayout>
#include <algorithm>
#include <chrono>
#include <cmath>

using namespace atri;
using namespace desktop;
using Json = nlohmann::json;

namespace
{
std::chrono::sys_days CalendarDay(QDate date)
{
    // 部分标准库下 Qt 不提供 toStdSysDays。日期已按统计时区划分，直接取日差，避免再次换算时区。
    return std::chrono::sys_days(std::chrono::days(QDate(1970, 1, 1).daysTo(date)));
}

QString Duration(qint64 seconds)
{
    if (seconds < 60 && seconds > 0)
    {
        return QString::number(seconds) + " s";
    }
    if (seconds < 3600 && seconds > 0)
    {
        return QString::number(seconds / 60) + " min";
    }
    return QLocale().toString(seconds / 3600.0, 'f', seconds % 3600 ? 1 : 0) + " h";
}

QVBoxLayout* Card(QBoxLayout* parent, const QString& title, QLabel* value = nullptr)
{
    auto* card = new QFrame;
    card->setObjectName("metric");
    auto* column = new QVBoxLayout(card);
    column->setContentsMargins(18, 14, 18, 14);
    column->setSpacing(9);
    auto* row = new QHBoxLayout;
    row->addWidget(Label(title, TextRole::CardTitle), 1);
    if (value)
    {
        row->addWidget(value);
    }
    column->addLayout(row);
    parent->addWidget(card, 1);
    return column;
}

QColor Strength(QColor color, qint64 seconds)
{
    color.setAlpha(seconds >= 7200 ? 255 : seconds >= 3600 ? 185 : seconds >= 900 ? 125 : seconds ? 70 : 25);
    return color;
}

// 两张图按日复用命中区域。键盘、鼠标与图形读取同一份按时区拆分的有效秒数。
class DayChart final : public QWidget
{
  public:
    DayChart(bool annual, QLabel* caption) : annual_(annual), caption_(caption)
    {
        setObjectName(annual ? "yearHeatmap" : "dailyChart");
        setAccessibleName(annual ? Ui("年度游玩热力图", "Annual activity", "年間ヒートマップ")
                                 : Ui("每日游玩时长", "Daily playtime", "日別プレイ時間"));
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setFixedHeight(annual ? 142 : 153);
        setMinimumWidth(405);
    }

    void Load(const PlayOverview& view, const QDate& through, int length)
    {
        first_ = annual_ ? QDate(through.year(), 1, 1) : through.addDays(1 - length);
        const int count = annual_ ? first_.daysInYear() : length;
        values_.clear();
        areas_.clear();
        int active = 0;
        qint64 sum = 0;
        const auto firstDay = CalendarDay(first_);
        for (int i = 0; i < count; ++i)
        {
            const auto it = view.daily.find(firstDay + std::chrono::days(i));
            const auto seconds = it == view.daily.end() ? 0 : it->second;
            values_.append(seconds);
            active += seconds > 0;
            sum += seconds;
        }
        summary_ =
            annual_
                ? QString(Ui("%1 年   ·   游玩 %2 天", "%1   ·   %2 active days", "%1 年   ·   %2 日プレイ"))
                      .arg(through.year())
                      .arg(active)
                : first_.toString("MM/dd") + " – " + through.toString("MM/dd") + "   ·   " + Duration(sum);
        last_ = static_cast<int>(first_.daysTo(through));
        Select(-1);
    }

  private:
    void Select(int day)
    {
        selected_ = day;
        QString text = summary_;
        if (day >= 0)
        {
            const auto time = values_[day];
            text = first_.addDays(day).toString(Qt::ISODate) + "    " +
                   (time ? ReportDuration(time) : QString(Ui("无游玩记录", "No playtime", "プレイ記録なし")));
        }
        caption_->setText(text);
        setAccessibleDescription(text);
        update();
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        const auto point = event->position();
        for (int i = 0; i < areas_.size(); ++i)
        {
            if (areas_[i].contains(point))
            {
                if (i != selected_)
                {
                    Select(i);
                }
                return;
            }
        }
        if (selected_ >= 0)
        {
            Select(-1);
        }
    }
    void leaveEvent(QEvent*) override
    {
        Select(-1);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        int step = 0;
        switch (event->key())
        {
        case Qt::Key_Left:
            step = annual_ ? -7 : -1;
            break;
        case Qt::Key_Right:
            step = annual_ ? 7 : 1;
            break;
        case Qt::Key_Up:
            step = -1;
            break;
        case Qt::Key_Down:
            step = 1;
            break;
        case Qt::Key_Escape:
            Select(-1);
            return;
        default:
            QWidget::keyPressEvent(event);
            return;
        }
        if (!values_.empty())
        {
            Select(qBound(0, selected_ < 0 ? last_ : selected_ + step, static_cast<int>(values_.size()) - 1));
        }
    }
    void focusInEvent(QFocusEvent*) override
    {
        if (selected_ < 0 && !values_.empty())
        {
            Select(last_);
        }
    }
    void focusOutEvent(QFocusEvent*) override
    {
        Select(-1);
    }
    void paintEvent(QPaintEvent*) override
    {
        if (values_.empty())
        {
            return;
        }
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        auto f = font();
        f.setPixelSize(12);
        p.setFont(f);
        areas_.clear();
        if (annual_)
        {
            Heatmap(p);
        }
        else
        {
            Bars(p);
        }
    }

    void Heatmap(QPainter& p)
    {
        const auto accent = palette().accent().color();
        const int shift = first_.dayOfWeek() - 1;
        const int weeks = (shift + static_cast<int>(values_.size()) + 6) / 7;
        const qreal dx = (width() - 42.0) / weeks;
        const qreal dy = 14;
        QLocale locale(Ui("zh_CN", "en_US", "ja_JP"));
        p.setPen(palette().placeholderText().color());
        for (int i = 1; i <= 7; i += 2)
        {
            p.drawText(QRectF(0, 19 + (i - 1) * dy, 38, dy), Qt::AlignVCenter,
                       locale.dayName(i, QLocale::ShortFormat));
        }
        for (int month = 1; month <= 12; ++month)
        {
            const auto start = first_.daysTo(QDate(first_.year(), month, 1));
            const auto x = 42 + ((start + shift + 3) / 7) * dx;
            if (dx >= 9 || month % 2)
            {
                p.drawText(QRectF(x, 0, 4 * dx, 16), Qt::AlignLeft,
                           locale.monthName(month, QLocale::ShortFormat));
            }
        }
        for (int i = 0; i < values_.size(); ++i)
        {
            const int index = i + shift;
            QRectF cell(42 + index / 7 * dx, 19 + index % 7 * dy, dx, dy);
            areas_.append(cell);
            p.setPen(i == selected_ ? QPen(palette().text(), 1.5) : QPen(Qt::NoPen));
            p.setBrush(Strength(accent, values_[i]));
            p.setOpacity(i > last_ ? 0.4 : 1);
            p.drawRoundedRect(cell.adjusted(1, 1, -1, -1), 2, 2);
        }
        p.setOpacity(1);
        p.setPen(palette().placeholderText().color());
        p.drawText(QRect(0, 122, width() - 124, 18), Qt::AlignRight | Qt::AlignVCenter,
                   Ui("少", "Less", "少"));
        p.drawText(QRect(width() - 40, 122, 40, 18), Qt::AlignRight | Qt::AlignVCenter,
                   Ui("多", "More", "多"));
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 5; ++i)
        {
            p.setBrush(Strength(accent, i == 0 ? 0 : i == 1 ? 1 : i == 2 ? 900 : i == 3 ? 3600 : 7200));
            p.drawRoundedRect(QRect(width() - 116 + i * 15, 126, 11, 11), 2, 2);
        }
    }

    void Bars(QPainter& p)
    {
        const auto peak = std::ranges::max(values_);
        const auto unit = peak > 7200 ? 3600 : peak > 1800 ? 900 : peak > 180 ? 300 : 60;
        const auto step = std::max<qint64>(1, (peak + 3 * unit - 1) / (3 * unit)) * unit;
        const qreal base = height() - 25;
        const qreal dy = (base - 10) / 3;
        const qreal dx = (width() - 64.0) / values_.size();
        const auto accent = palette().accent().color();
        for (int i = 0; i <= 3; ++i)
        {
            const auto y = base - i * dy;
            p.setPen(palette().placeholderText().color());
            p.drawText(QRectF(0, y - 10, 52, 20), Qt::AlignVCenter, i ? Duration(i * step) : "0");
            p.setPen(QPen(palette().alternateBase(), 1));
            p.drawLine(QPointF(54, y), QPointF(width() - 4, y));
        }
        const int stride = std::max(1, static_cast<int>(std::ceil(61 / dx)));
        for (int i = 0; i < values_.size(); ++i)
        {
            const qreal x = 54 + i * dx;
            const auto seconds = values_[i];
            const qreal h = seconds ? std::max<qreal>(3, dy * seconds / step) : 0;
            const qreal w = std::min(36.0, dx * 0.72);
            areas_.append(QRectF(x, 0, dx, height()));
            p.setPen(Qt::NoPen);
            if (i == selected_)
            {
                p.setBrush(palette().alternateBase());
                p.drawRoundedRect(QRectF(x, 1, dx, base), 4, 4);
            }
            if (h > 0)
            {
                p.setBrush(Strength(accent, i == selected_ || seconds == peak ? 7200 : 3600));
                p.drawRoundedRect(QRectF(x + (dx - w) / 2, base - h, w, h), std::min(4.0, w / 2),
                                  std::min(4.0, h / 2));
            }
            if ((values_.size() - 1 - i) % stride == 0)
            {
                p.setPen(palette().placeholderText().color());
                p.drawText(QRectF(std::min(width() - 56.0, x + dx / 2 - 28), base + 6, 56, 18),
                           Qt::AlignCenter, first_.addDays(i).toString("MM/dd"));
            }
        }
        if (!peak)
        {
            p.setPen(palette().placeholderText().color());
            p.drawText(rect(), Qt::AlignCenter,
                       Ui("这段时间还没有游玩记录", "No playtime in this period",
                          "この期間のプレイ記録はありません"));
        }
    }

    bool annual_;
    QLabel* caption_;
    QDate first_;
    QString summary_;
    QList<qint64> values_;
    QList<QRectF> areas_;
    int selected_ = -1, last_ = 0;
};

class StateRing final : public QWidget
{
  public:
    explicit StateRing(const std::map<std::string, int>& statuses)
    {
        for (const auto& [code, n] : statuses)
        {
            if (code == "wishlist")
            {
                continue;
            }
            const auto state = StatusFor(Text(code));
            total += n;
            if (code == "completed")
            {
                completed = n;
            }
            parts.emplace_back(state, n);
        }
        setMinimumSize(224, 166);
        setAccessibleName(
            QString(Ui("已通关 %1 / %2", "Completed %1 of %2", "クリア %1 / %2")).arg(completed).arg(total));
    }
    int total = 0, completed = 0;

  private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const int size = qBound(80, width() - 158, 126);
        const QRect ring(10, (height() - size) / 2, size, size);
        int angle = 90 * 16;
        int y = (height() - static_cast<int>(parts.size()) * 29) / 2;
        p.setPen(QPen(palette().alternateBase(), 12));
        p.drawEllipse(ring);
        for (const auto& [state, count] : parts)
        {
            const int span = qRound(5760.0 * count / total);
            const QColor color(state.color);
            p.setPen(QPen(color, 12, Qt::SolidLine, Qt::FlatCap));
            p.drawArc(ring, angle, -span);
            angle -= span;
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawEllipse(QPoint(size + 36, y + 14), 5, 5);
            p.setPen(palette().text().color());
            p.drawText(QRect(size + 49, y, width() - size - 79, 28), Qt::AlignVCenter, state.name);
            p.drawText(QRect(width() - 48, y, 48, 28), Qt::AlignRight | Qt::AlignVCenter,
                       QString::number(count));
            y += 29;
        }
        auto f = font();
        f.setPixelSize(21);
        f.setBold(true);
        p.setFont(f);
        p.setPen(palette().text().color());
        p.drawText(ring.translated(0, -10), Qt::AlignCenter,
                   total ? QString::number(qRound(100.0 * completed / total)) + "%" : "—");
        p.setFont(font());
        p.setPen(palette().placeholderText().color());
        p.drawText(ring.translated(0, 14), Qt::AlignCenter, Ui("通关率", "Cleared", "クリア率"));
    }
    std::vector<std::pair<Status, int>> parts;
};

void Metric(QHBoxLayout* row, const char* name, const QString& value, const QString& hint)
{
    auto* tile = new QFrame;
    tile->setObjectName("metric");
    auto* box = new QVBoxLayout(tile);
    box->setContentsMargins(16, 12, 16, 12);
    box->setSpacing(4);
    box->addWidget(Label(name));
    auto* number = Label(value, TextRole::LargeMetric);
    number->setToolTip(hint);
    box->addWidget(number);
    row->addWidget(tile, 1);
}

void Entries(QVBoxLayout* layout, const std::vector<PlayEntry>& entries, bool ranking, int offset)
{
    if (entries.empty())
    {
        auto* empty = Label(Ui("暂无游玩记录", "No sessions in this period", "プレイ記録はありません"));
        empty->setAlignment(Qt::AlignCenter);
        layout->addWidget(empty, 1);
        return;
    }
    for (int i = 0; i < std::min<int>(5, static_cast<int>(entries.size())); ++i)
    {
        const auto& entry = entries[i];
        auto* row = new QHBoxLayout;
        row->setSpacing(12);
        const auto title = Text(entry.title);
        auto* name = Label(title, TextRole::Body, "statGame");
        name->setMinimumHeight(26);
        name->setToolTip(title.toHtmlEscaped());
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        if (ranking)
        {
            row->addWidget(Label(QString::number(i + 1).rightJustified(2, '0')));
            row->addWidget(name, 3);
            auto* bar = new QProgressBar;
            bar->setRange(0, 1000);
            bar->setValue(std::max(1, qRound(1000.0 * entry.seconds / entries.front().seconds)));
            bar->setTextVisible(false);
            bar->setFixedHeight(7);
            bar->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            bar->setAccessibleName(title);
            row->addWidget(bar, 2);
        }
        else
        {
            const auto date = QDateTime::fromSecsSinceEpoch(entry.start.time_since_epoch().count(),
                                                            QTimeZone::fromSecondsAheadOfUtc(offset * 60));
            row->addWidget(Label(date.toString("yyyy-MM-dd  HH:mm")));
            row->addWidget(name, 1);
        }
        auto* time = Label(Duration(entry.seconds), TextRole::Body, "statGame");
        time->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        time->setMinimumWidth(64);
        time->setToolTip(ReportDuration(entry.seconds));
        row->addWidget(time);
        layout->addLayout(row);
    }
    layout->addStretch();
}

QWidget* Dashboard(const PlayOverview& view, const QDate& through, int length, int offset)
{
    auto* panel = new QWidget;
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(14);
    auto* metrics = new QHBoxLayout;
    metrics->setSpacing(12);
    layout->addLayout(metrics);
    auto* ring = new StateRing(view.statuses);
    qint64 month = 0;
    for (auto it = view.daily.lower_bound(CalendarDay(QDate(through.year(), through.month(), 1)));
         it != view.daily.end(); ++it)
    {
        month += it->second;
    }
    Metric(metrics, Ui("总游玩时长", "Total playtime", "総プレイ時間"), Duration(view.total),
           ReportDuration(view.total));
    const auto current = QDateTime::currentDateTimeUtc().addSecs(offset * 60).date();
    Metric(metrics,
           through == current ? Ui("本月游玩", "This month", "今月") : Ui("12 月游玩", "December", "12 月"),
           Duration(month), ReportDuration(month));
    Metric(metrics, Ui("已通关", "Completed", "クリア済"), QLocale().toString(ring->completed),
           ring->accessibleName());
    Metric(metrics, Ui("拥有游戏", "Games owned", "所持作品"), QLocale().toString(ring->total),
           Ui("不含想玩、隐藏及排除的作品", "Excludes wishlist, hidden and excluded games",
              "欲しい作品・非表示・除外作品は集計対象外"));
    for (bool annual : {false, true})
    {
        auto* note = Label("");
        auto* card = Card(layout,
                          annual ? Ui("年度游玩热力图", "Annual activity", "年間ヒートマップ")
                                 : Ui("每日游玩时长", "Daily playtime", "日別プレイ時間"),
                          note);
        auto* chart = new DayChart(annual, note);
        chart->Load(view, through, length);
        card->addWidget(chart);
    }
    auto* split = new QHBoxLayout;
    split->setSpacing(14);
    layout->addLayout(split);
    auto* rank = Card(split, Ui("游玩时间排行", "Most played", "プレイ時間ランキング"), Label("TOP 5"));
    Entries(rank, view.ranking, true, offset);
    auto* status = Card(split, Ui("游戏完成状态", "Game status", "プレイ状況"));
    status->addWidget(ring);
    split->setStretch(0, 6);
    split->setStretch(1, 5);
    Entries(Card(layout, Ui("最近游玩记录", "Recent sessions", "最近のプレイ記録")), view.recent, false,
            offset);
    layout->addStretch();
    return panel;
}

void ShowBreakdown(QWidget& parent, const Json& report)
{
    QDialog dialog(&parent);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(
        QString(Ui("%1 年统计详情", "%1 breakdown", "%1 年の統計詳細")).arg(report.at("year").get<int>()));
    dialog.resize(640, 560);
    QVBoxLayout layout(&dialog);
    auto* details = new QPlainTextEdit;
    details->setReadOnly(true);
    layout.addWidget(details);
    QString lines = QString(Ui("游玩 %1 次    最长连续 %2 天    最长单次 %3",
                               "%1 sessions    %2 day streak    Longest session %3",
                               "プレイ %1 回    最長 %2 日連続    最長時間 %3"))
                        .arg(report.at("sessions").get<int>())
                        .arg(report.at("streak_days").get<int>())
                        .arg(ReportDuration(report.at("longest_seconds"))) +
                    "\n\n";
    lines += QString(Ui("完整排行", "All games", "全作品の順位")) + "\n";
    for (const auto& game : report.at("ranking"))
    {
        lines += QString::fromStdString(game.at("title")) + "    " +
                 QString(Ui("%1 次", "%1 sessions", "%1 回")).arg(game.at("sessions").get<int>()) + "    " +
                 ReportDuration(game.at("seconds")) + "\n";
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

    details->setPlainText(lines);
    dialog.exec();
}
} // namespace

QWidget* LibraryWindow::StatisticsPage()
{
    auto* page = new QWidget;
    page->setObjectName("statisticsPage");
    page->setProperty("libraryReport", true);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(20, 16, 20, 22);
    layout->setSpacing(14);
    auto* header = new QFormLayout;
    header->setRowWrapPolicy(QFormLayout::WrapLongRows);
    header->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto* title = new QWidget;
    auto* heading = new QHBoxLayout(title);
    heading->setContentsMargins(0, 0, 0, 0);
    heading->addWidget(Label(Ui("游玩统计", "Play stats", "プレイ統計"), TextRole::Heading));
    auto* range = new QComboBox;
    range->setObjectName("playRange");
    range->setAccessibleName(Ui("统计范围", "Period", "集計期間"));
    for (int days : {7, 30, 90})
    {
        range->addItem(QString(Ui("最近 %1 天", "Last %1 days", "直近 %1 日間")).arg(days), days);
    }
    range->setCurrentIndex(1);
    heading->addWidget(range);
    auto* tools = new QHBoxLayout;
    tools->addStretch();
    auto* filter = new ReportFilter(library_, true);
    tools->addWidget(filter);
    auto* reload = Button(Ui("刷新", "Refresh", "更新"), "reloadStats", ButtonRole::Tertiary);
    tools->addWidget(reload);
    auto* details = Button(Ui("统计详情", "Year details", "年間詳細"), "statsDetails", ButtonRole::Tertiary);
    tools->addWidget(details);
    auto* save = Button(Ui("导出年度报告", "Export year", "年報を出力"));
    auto* menu = new QMenu(save);
    save->setMenu(menu);
    tools->addWidget(save);
    header->addRow(title, tools);
    layout->addLayout(header);
    auto* loading = Label(Ui("正在汇总游玩记录…", "Reading sessions…", "プレイ記録を集計中…"));
    layout->addWidget(loading);
    auto* body = new QVBoxLayout;
    layout->addLayout(body, 1);
    auto refresh = [this, page, filter, range, body, loading]
    {
        if (body->count())
        {
            auto* old = body->takeAt(0);
            old->widget()->hide();
            old->widget()->deleteLater();
            delete old;
        }
        loading->show();
        const auto generation = page->property("generation").toInt() + 1;
        page->setProperty("generation", generation);
        const auto query = filter->query;
        const int length = range->currentData().toInt();
        const auto today = QDateTime::currentDateTimeUtc().addSecs(query.offsetMinutes * 60).date();
        const auto through = today.year() == query.year ? today : QDate(query.year, 12, 31);
        RunAsync(
            *page,
            [library = library_, query, through, length]
            {
                return Overview(library, query, CalendarDay(through), length);
            },
            [this, page, body, loading, generation, through, length,
             query](const Result<PlayOverview>& result)
            {
                if (generation != page->property("generation").toInt())
                {
                    return;
                }
                loading->hide();
                if (const auto* error = std::get_if<Error>(&result))
                {
                    Report(*error);
                    return;
                }
                body->addWidget(
                    Dashboard(std::get<PlayOverview>(result), through, length, query.offsetMinutes));
            });
    };
    connect(range, &QComboBox::currentIndexChanged, page, refresh);
    connect(reload, &QPushButton::clicked, page, refresh);
    filter->changed = refresh;

    auto render = [this, page, filter](const QString& format)
    {
        QString path;
        if (!format.isEmpty())
        {
            path = QFileDialog::getSaveFileName(
                page, format, "ATRIBOX-" + QString::number(filter->query.year) + "." + format,
                format + " (*." + format + ")");
            if (path.isEmpty())
            {
                return;
            }
        }
        // 导出前重新读取隐私和排除项，年度明细与所有导出格式保持同一口径。
        auto result = Statistics(library_, filter->query);
        if (auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        const auto& report = std::get<Json>(result);
        if (format.isEmpty())
        {
            ShowBreakdown(*page, report);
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
            QMessageBox::warning(page, brandName, output.errorString());
        }
    };

    connect(details, &QPushButton::clicked, page,
            [render]
            {
                render(QString());
            });
    const QStringList formats = QStringList() << "png" << "html" << "json" << "csv";
    for (const auto& format : formats)
    {
        connect(menu->addAction(format.toUpper()), &QAction::triggered, page,
                [render, format]
                {
                    render(format);
                });
    }
    refresh();
    return page;
}
