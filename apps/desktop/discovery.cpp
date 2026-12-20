#include "application/discovery.hpp"
#include "async.hpp"
#include "library_window.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

using namespace atri;

void LibraryWindow::dragEnterEvent(QDragEnterEvent* event)
{
    const auto urls = event->mimeData()->urls();
    if (!urls.isEmpty() && urls.first().isLocalFile())
    {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

void LibraryWindow::dropEvent(QDropEvent* event)
{
    // 只将位置带入预览，绝不向拖动来源报告移动文件。
    event->setDropAction(Qt::CopyAction);
    event->accept();
    const auto urls = event->mimeData()->urls();
    for (const auto& url : urls)
    {
        if (url.isLocalFile())
        {
            Scan(QDir::toNativeSeparators(url.toLocalFile()));
        }
    }
}

void LibraryWindow::Scan(const QString& root)
{
    auto games = library_.List();
    if (const auto* error = std::get_if<Error>(&games))
    {
        Report(*error);
        return;
    }
    QDialog dialog(this);
    dialog.setStyleSheet("QDialog { background: #f5f8fc; } "
                         "QTableWidget { border: 1px solid #dce5f0; border-radius: 7px; "
                         "background: white; alternate-background-color: #f8faff; } "
                         "QHeaderView::section { padding: 8px; background: #edf3fb; "
                         "color: #526e90; border: 0; } "
                         "QTableWidget::item:selected { background: #dcecff; color: #165aab; }");
    dialog.setWindowTitle("扫描与导入");
    dialog.resize(920, 552);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(14);
    auto* location = new QHBoxLayout;
    QLineEdit path(root);
    path.setPlaceholderText("选择目录，或拖入 .exe、.lnk、文件夹");
    QPushButton folder("目录…"), file("文件…"), scan("扫描");
    location->addWidget(&path, 1);
    location->addWidget(&folder);
    location->addWidget(&file);
    location->addWidget(&scan);
    scan.setDefault(true);
    layout->addLayout(location);
    auto* options = new QHBoxLayout;
    QSpinBox depth;
    depth.setRange(0, 32);
    depth.setValue(3);
    QCheckBox steam("读取 Steam 清单");
    QLineEdit ignore;
    ignore.setPlaceholderText("忽略文件名或目录名，用分号分隔");
    options->addWidget(new QLabel("子目录深度"));
    options->addWidget(&depth);
    options->addSpacing(12);
    options->addWidget(&ignore, 1);
    options->addWidget(&steam);
    layout->addLayout(options);

    auto* monitors = new QHBoxLayout;
    QComboBox saved;
    saved.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    saved.setPlaceholderText("选择监听目录查看待确认的程序");
    QPushButton watch("监听当前目录"), unwatch("取消监听");
    monitors->addWidget(&saved, 1);
    monitors->addWidget(&watch);
    monitors->addWidget(&unwatch);
    layout->addLayout(monitors);

    QTableWidget table(0, 5);
    table.setHorizontalHeaderLabels(QStringList()
                                    << "作品标题" << "版本" << "识别结果" << "程序路径" << "登记结果");
    table.horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table.verticalHeader()->hide();
    table.verticalHeader()->setDefaultSectionSize(38);
    table.setWordWrap(false);
    table.setTextElideMode(Qt::ElideMiddle);
    table.setShowGrid(false);
    table.setColumnWidth(0, 170);
    table.setColumnWidth(2, 170);
    table.setColumnWidth(4, 140);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setAlternatingRowColors(true);
    layout->addWidget(&table, 1);
    QLabel status("仅扫描指定位置。双击修改标题和版本，按住 Ctrl 或 Shift 选择多行。");
    status.setTextFormat(Qt::PlainText);
    status.setWordWrap(true);
    layout->addWidget(&status);
    auto* actions = new QHBoxLayout;
    QComboBox target;
    target.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    target.addItem("为每个选中程序新建作品");
    for (const auto& game : std::get<Games>(games))
    {
        target.addItem(QString::fromStdString(game.title + "  ·  " + game.id),
                       QString::fromStdString(game.id));
        target.setItemData(target.count() - 1, static_cast<qlonglong>(game.revision), Qt::UserRole + 1);
    }
    QPushButton apply("确认导入所选"), done("关闭");
    apply.setObjectName("primary");
    actions->addWidget(new QLabel("登记到"));
    actions->addWidget(&target, 1);
    actions->addWidget(&apply);
    actions->addWidget(&done);
    layout->addLayout(actions);

    std::vector<Candidate> candidates;
    std::string selected;
    const auto updateAction = [&]
    {
        const auto count = table.selectionModel()->selectedRows().size();
        apply.setEnabled(count > 0 && (count == 1 || target.currentIndex() == 0));
    };
    const auto browse = [&](const QString& value)
    {
        if (!value.isEmpty())
        {
            path.setText(QDir::toNativeSeparators(value));
        }
    };
    connect(&folder, &QPushButton::clicked, &dialog,
            [&]
            {
                browse(QFileDialog::getExistingDirectory(&dialog, "选择要扫描的目录"));
            });
    connect(&file, &QPushButton::clicked, &dialog,
            [&]
            {
                browse(QFileDialog::getOpenFileName(&dialog, "选择程序或快捷方式", QString(),
                                                    "启动程序 (*.exe *.lnk)", nullptr,
                                                    QFileDialog::DontResolveSymlinks));
            });
    connect(&table, &QTableWidget::itemSelectionChanged, &dialog, updateAction);
    connect(&target, &QComboBox::currentIndexChanged, &dialog, updateAction);
    const auto invalidate = [&]
    {
        table.setRowCount(0);
        status.setText("扫描条件已变更，请重新扫描。");
    };
    connect(&path, &QLineEdit::textChanged, &dialog, invalidate);
    connect(&ignore, &QLineEdit::textChanged, &dialog, invalidate);
    connect(&depth, &QSpinBox::valueChanged, &dialog, invalidate);
    connect(&steam, &QCheckBox::toggled, &dialog, invalidate);
    const auto setControls = [&](bool enabled)
    {
        for (auto* control : dialog.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        {
            if (control != &done && control != &status && control != &apply)
            {
                control->setEnabled(enabled);
            }
        }
        unwatch.setEnabled(enabled && saved.currentIndex() >= 0);
        updateAction();
    };
    const auto readOptions = [&]
    {
        ScanOptions request;
        request.root = path.text().trimmed().toStdWString();
        request.depth = depth.value();
        request.steam = steam.isChecked();
        for (const auto& name : ignore.text().split(';', Qt::SkipEmptyParts))
        {
            request.ignore.push_back(name.trimmed().toStdString());
        }

        return request;
    };
    WatchedRoots roots;
    const auto reload = [&]
    {
        saved.clear();
        auto result = Watches(library_);
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        roots = std::get<WatchedRoots>(std::move(result));
        for (const auto& item : roots)
        {
            const auto summary = item.state == "ready"     ? QString("%1 项待确认").arg(item.pending.size())
                                 : item.state == "pending" ? QString("等待扫描")
                                                           : QString("目录不可用");
            saved.addItem(summary + "  ·  " + QString::fromStdWString(item.options.root.wstring()),
                          QString::fromStdString(item.id));
        }
        saved.setCurrentIndex(-1);
        unwatch.setEnabled(false);
    };
    connect(&saved, &QComboBox::activated, &dialog,
            [&](int index)
            {
                const auto& item = roots.at(index).options;
                path.setText(QString::fromStdWString(item.root.wstring()));
                depth.setValue(item.depth);
                steam.setChecked(item.steam);
                QStringList excludes;
                for (const auto& name : item.ignore)
                {
                    excludes << QString::fromStdString(name);
                }
                ignore.setText(excludes.join(";"));
                unwatch.setEnabled(true);
                scan.click();
            });
    connect(&watch, &QPushButton::clicked, &dialog,
            [&]
            {
                setControls(false);
                RunAsync(
                    dialog,
                    [lib = library_, request = readOptions()]
                    {
                        return Watch(lib, request);
                    },
                    [&](const Result<std::string>& result)
                    {
                        setControls(true);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            Report(*error);
                            return;
                        }
                        reload();
                        status.setText("已开始持续监听，发现的新程序需手动确认。");
                    });
            });
    connect(&unwatch, &QPushButton::clicked, &dialog,
            [&]
            {
                if (saved.currentIndex() >= 0)
                {
                    const auto result = Unwatch(library_, saved.currentData().toString().toStdString());
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        Report(*error);
                        return;
                    }
                    reload();
                    status.setText("已取消该目录的监听，已登记的作品将保留。");
                }
            });
    reload();
    connect(&done, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(&scan, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto request = readOptions();
                table.setRowCount(0);
                setControls(false);
                status.setText("正在读取目录…");
                RunAsync(
                    dialog,
                    [library = library_, request]
                    {
                        return Discover(library, request);
                    },
                    [&](Result<ScanResult> result)
                    {
                        setControls(true);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            status.setText(QString::fromStdString(error->message));
                            return;
                        }
                        auto& found = std::get<ScanResult>(result);
                        candidates = std::move(found.candidates);
                        table.setRowCount(static_cast<int>(candidates.size()));
                        for (int i = 0; i < table.rowCount(); ++i)
                        {
                            const auto& c = candidates[i];
                            const bool used = !c.installation_id.empty();
                            const auto reason = c.steam_app_id.empty()
                                                    ? c.reason + "  " + c.engine
                                                    : "Steam " + c.steam_app_id + "  " + c.reason;
                            const auto values = QStringList() << QString::fromStdString(c.title)
                                                              << QString::fromStdString(c.edition)
                                                              << QString::fromStdString(reason)
                                                              << QString::fromStdString(c.executable)
                                                              << (used                       ? "已登记"
                                                                  : c.matching_games.empty() ? "待确认"
                                                                                             : "有同名作品");
                            for (int col = 0; col < values.size(); ++col)
                            {
                                auto* cell = new QTableWidgetItem(values.at(col));
                                if (used || col > 1)
                                {
                                    cell->setFlags(used ? Qt::NoItemFlags
                                                        : Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                                }
                                if (col == 3)
                                {
                                    cell->setToolTip(values.at(col).toHtmlEscaped());
                                }
                                table.setItem(i, col, cell);
                            }
                        }
                        status.setText(
                            QString("发现 %1 个程序，跳过 %2 项。可编辑标题、版本，关联已有作品时请单选。")
                                .arg(candidates.size())
                                .arg(found.skipped.size()));
                        if (!found.steam_libraries.empty())
                        {
                            QStringList roots;
                            for (const auto& name : found.steam_libraries)
                            {
                                roots << QString::fromStdString(name);
                            }
                            status.setText(status.text() + "\n清单中的库 · " + roots.join("   "));
                        }
                        updateAction();
                    });
            });
    connect(
        &apply, &QPushButton::clicked, &dialog,
        [&]
        {
            const auto rows = table.selectionModel()->selectedRows();
            int success = 0;
            for (const auto& index : rows)
            {
                const auto row = index.row();
                const auto& c = candidates.at(row);
                if (!c.installation_id.empty() || !table.item(row, 0)->flags().testFlag(Qt::ItemIsEnabled))
                {
                    continue;
                }
                const auto edition = table.item(row, 1)->text().toStdString();
                const auto program = QString::fromStdString(c.executable).toStdWString();
                const auto result =
                    target.currentIndex() == 0
                        ? library_.Add(table.item(row, 0)->text().toStdString(), edition, program,
                                       c.steam_app_id)
                        : library_.Install(target.currentData().toString().toStdString(), edition, program,
                                           target.currentData(Qt::UserRole + 1).toLongLong(), c.steam_app_id);
                auto* cell = table.item(row, 4);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    cell->setText(QString::fromStdString(error->message));
                    continue;
                }
                const auto& game = std::get<Game>(result);
                selected = game.id;
                if (target.currentIndex() > 0)
                {
                    target.setItemData(target.currentIndex(), static_cast<qlonglong>(game.revision),
                                       Qt::UserRole + 1);
                }
                cell->setText(target.currentIndex() == 0 ? "已新建" : "已关联");
                ++success;
                for (int col = 0; col < table.columnCount(); ++col)
                {
                    table.item(row, col)->setFlags(Qt::NoItemFlags);
                }
            }
            table.clearSelection();
            status.setText(QString("已登记 %1 项，未登记 %2 项。").arg(success).arg(rows.size() - success));
        });
    updateAction();
    dialog.exec();
    if (!selected.empty())
    {
        ClearFilters();
        Refresh(selected);
    }
}
