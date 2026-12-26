#include "reports.hpp"
#include "async.hpp"
#include "ui.hpp"
#include "widgets.hpp"

#include <QCheckBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QSettings>
#include <QSpinBox>
#include <QTableWidget>
#include <QTreeWidget>
#include <QVBoxLayout>

using namespace atri;
using namespace desktop;
using Json = nlohmann::json;

ReportFilter::ReportFilter(const Library& library, bool dated) : library_(library), dated_(dated)
{
    setObjectName("reportFilter");
    QSettings settings(PathText(library_.File().parent_path() / "desktop.ini"), QSettings::IniFormat);
    query.offsetMinutes = settings.value("offset", QDateTime::currentDateTime().offsetFromUtc() / 60).toInt();
    query.year = QDateTime::currentDateTimeUtc().addSecs(query.offsetMinutes * 60).date().year();
    UpdateLabel();
    connect(this, &QPushButton::clicked, this, &ReportFilter::Edit);
}

void ReportFilter::UpdateLabel()
{
    QString text = dated_ ? QString::number(query.year) + "  ·  " + Ui("筛选", "Filter", "絞り込み")
                          : QString(Ui("排除作品", "Exclude games", "作品を除外"));
    if (!query.exclude.empty())
    {
        text += QString(" (%1)").arg(query.exclude.size());
    }
    setText(text);
    setToolTip(
        dated_ ? QString(Ui("年份、时区与排除作品", "Year, time zone and exclusions", "年・時差・除外作品"))
               : text);
}

void ReportFilter::Edit()
{
    const auto games = library_.List();
    if (const auto* error = std::get_if<Error>(&games))
    {
        QMessageBox::warning(this, brandName, ErrorText(*error));
        return;
    }
    QDialog dialog(this);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(toolTip());
    dialog.resize(460, 510);
    QVBoxLayout layout(&dialog);
    QSpinBox year, offset;
    if (dated_)
    {
        auto* row = new QHBoxLayout;
        year.setRange(1000, 9998);
        year.setValue(query.year);
        offset.setRange(-720, 840);
        offset.setSingleStep(15);
        offset.setSuffix(" min");
        offset.setValue(query.offsetMinutes);
        row->addWidget(new QLabel(Ui("年份", "Year", "年")));
        row->addWidget(&year);
        row->addSpacing(12);
        row->addWidget(new QLabel("UTC"));
        row->addWidget(&offset);
        layout.addLayout(row);
    }
    QLineEdit search;
    search.setPlaceholderText(Ui("搜索要排除的作品", "Find games to exclude", "除外する作品を検索"));
    search.setClearButtonEnabled(true);
    layout.addWidget(&search);
    QListWidget list;
    layout.addWidget(&list);
    const std::set<std::string> excluded(query.exclude.begin(), query.exclude.end());
    for (const auto& game : std::get<Games>(games))
    {
        auto* item = new QListWidgetItem(Text(game.title) + "  ·  " + Text(game.id).left(8), &list);
        item->setData(Qt::UserRole, Text(game.id));
        item->setCheckState(excluded.contains(game.id) ? Qt::Checked : Qt::Unchecked);
    }
    connect(&search, &QLineEdit::textChanged, &list,
            [&](const QString& term)
            {
                for (int i = 0; i < list.count(); ++i)
                {
                    list.item(i)->setHidden(!list.item(i)->text().contains(term, Qt::CaseInsensitive));
                }
            });
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout.addWidget(&buttons);
    if (dialog.exec() != QDialog::Accepted)
    {
        return;
    }
    if (dated_)
    {
        query.year = year.value();
        query.offsetMinutes = offset.value();
        QSettings(PathText(library_.File().parent_path() / "desktop.ini"), QSettings::IniFormat)
            .setValue("offset", query.offsetMinutes);
    }
    query.exclude.clear();
    for (int i = 0; i < list.count(); ++i)
    {
        if (list.item(i)->checkState() == Qt::Checked)
        {
            query.exclude.push_back(list.item(i)->data(Qt::UserRole).toString().toStdString());
        }
    }
    UpdateLabel();
    changed();
}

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

class StorageView final : public QWidget
{
  public:
    explicit StorageView(const Library& library) : library_(library), filter_(library, false)
    {
        setProperty("keywords",
                    Ui("本机存储 存档 截图 本体 扫描", "Local storage saves screenshots game files scan",
                       "容量 セーブ スクリーンショット 本体 スキャン"));
        auto* storageLayout = new QVBoxLayout(this);
        auto* row = new QHBoxLayout;
        row->addWidget(Label(Ui("本机存储", "Local storage", "ローカル容量"), "title"));
        row->addStretch();
        row->addWidget(&filter_);
        auto* refresh = Button(Ui("刷新", "Refresh", "更新"), "storageRefresh");
        row->addWidget(refresh);
        storageLayout->addLayout(row);
        usage_.setObjectName("storageUsage");
        usage_.setMinimumHeight(230);
        usage_.setSelectionBehavior(QAbstractItemView::SelectRows);
        usage_.setShowGrid(false);
        usage_.setAlternatingRowColors(true);
        scan_.setText(Ui("扫描安装目录并统计本体", "Scan installed game files", "インストール先を集計"));

        usage_.setColumnCount(5);
        usage_.setHorizontalHeaderLabels(
            QStringList() << Ui("当前作品", "Game", "作品") << Ui("本体", "Game files", "本体")
                          << Ui("存档", "Saves", "セーブ") << Ui("存档去重", "Unique saves", "セーブ重複除外")
                          << Ui("截图", "Screenshots", "スクリーンショット"));
        usage_.setEditTriggers(QAbstractItemView::NoEditTriggers);
        usage_.verticalHeader()->hide();
        usage_.horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        usage_.horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
        storageLayout->addWidget(&usage_);
        auto* note =
            new QLabel(Ui("显示当前占用。扫描会跳过存档和私密设置，目录重叠或不可读时本体大小未知。",
                          "Current sizes. Scans skip saves and private settings. Shared or unreadable "
                          "folders have unknown size.",
                          "現在の使用量です。セーブと個人設定はスキャン対象外です。共有または読めないフ"
                          "ォルダーは不明と表示します。"));
        note->setWordWrap(true);
        note->setObjectName("caption");
        storageLayout->addWidget(note);
        storageLayout->addWidget(&scan_, 0, Qt::AlignLeft);

        filter_.changed = [this]
        {
            Load(false);
        };
        connect(refresh, &QPushButton::clicked, this,
                [this]
                {
                    Load(false);
                });
        connect(&scan_, &QPushButton::clicked, this,
                [this]
                {
                    Load(true);
                });
    }

  private:
    void showEvent(QShowEvent*) override
    {
        Load(false);
    }

    void hideEvent(QHideEvent*) override
    {
        ++generation_;
        usage_.setRowCount(0);
    }

    void Load(bool measure)
    {
        const auto current = ++generation_;
        usage_.setRowCount(0);
        if (!isVisible())
        {
            return;
        }
        scan_.setEnabled(false);
        RunAsync(
            *this,
            [library = library_, query = filter_.query, measure]
            {
                return StorageReport(library, query, measure);
            },
            [this, current](const Result<Json>& result)
            {
                if (current != generation_)
                {
                    return;
                }
                scan_.setEnabled(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    QMessageBox::warning(this, brandName, ErrorText(*error));
                    return;
                }
                ShowStorage(usage_, std::get<Json>(result));
            });
    }

    Library library_;
    ReportFilter filter_;
    QPushButton scan_;
    QTableWidget usage_;
    int generation_ = 0;
};
} // namespace

QWidget* StoragePage(const Library& library)
{
    return new StorageView(library);
}

void ShowTransferHistory(QWidget& parent, const Library& library, const QString& target)
{
    QDialog dialog(&parent);
    dialog.setWindowTitle(Ui("同步记录", "Sync history", "同期履歴"));
    dialog.setProperty("libraryReport", true);
    dialog.resize(920, 540);
    QVBoxLayout layout(&dialog);
    auto* row = new QHBoxLayout;
    QCheckBox current(QString(Ui("仅 %1", "Only %1", "%1 のみ")).arg(target));
    current.setChecked(!target.isEmpty());
    current.setVisible(!target.isEmpty());
    row->addWidget(&current);
    row->addStretch();
    ReportFilter filter(library, true);
    row->addWidget(&filter);
    layout.addLayout(row);
    QTreeWidget transfers;
    transfers.setAlternatingRowColors(true);
    transfers.setObjectName("transferHistory");
    transfers.setHeaderLabels(
        QStringList() << Ui("同步目标 / 日期", "Target / date", "同期先 / 日付")
                      << Ui("已测上传", "Uploaded", "送信量") << Ui("已测下载", "Downloaded", "受信量")
                      << Ui("操作", "Runs", "操作") << Ui("失败", "Failed", "失敗")
                      << Ui("重试", "Retries", "再試行") << Ui("未计量", "Unmeasured", "未計測"));
    transfers.header()->setStretchLastSection(false);
    transfers.header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    transfers.header()->setSectionResizeMode(0, QHeaderView::Stretch);
    layout.addWidget(&transfers);
    auto* legend =
        new QLabel(Ui("按完成日期统计，展开目标查看每日记录。流量含校验回读，仅汇总实测字节。Git "
                      "流量未知。涉及隐藏或排除作品的整次操作不显示。",
                      "Expand a target for daily totals. Measured bytes include verification reads. Git "
                      "traffic is unknown. Runs involving hidden or excluded games are omitted.",
                      "同期先を展開すると完了日別に表示します。実測値には検証の読み取りを含みます。Git "
                      "の転送量は不明です。非表示・除外作品を含む操作は表示しません。"));
    legend->setWordWrap(true);
    layout.addWidget(legend);

    const auto load = [&]
    {
        transfers.clear();
        const auto result =
            TransferReport(library, filter.query, current.isChecked() ? target.toStdString() : std::string());
        if (const auto* error = std::get_if<Error>(&result))
        {
            QMessageBox::warning(&dialog, brandName, ErrorText(*error));
            return;
        }
        ShowTransfers(transfers, std::get<Json>(result));
    };
    filter.changed = load;
    QObject::connect(&current, &QCheckBox::toggled, &dialog, load);
    QDialogButtonBox buttons(QDialogButtonBox::Close);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout.addWidget(&buttons);
    load();
    dialog.exec();
}
