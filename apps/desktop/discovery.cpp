#include "application/discovery.hpp"
#include "async.hpp"
#include "library_window.hpp"
#include "ui.hpp"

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
    if (urls.size() == 1 && urls.front().isLocalFile())
    {
        const QFileInfo file(urls.front().toLocalFile());
        const auto suffix = file.suffix().toLower();
        if (file.isDir() || (file.isFile() && (suffix == "exe" || suffix == "lnk")))
        {
            AddGame(file.filePath());
            return;
        }
    }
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
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("扫描与导入", "Scan and import", "スキャンと登録"));
    dialog.resize(920, 552);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(14);
    auto* location = new QHBoxLayout;
    QLineEdit path(root);
    path.setPlaceholderText(Ui("选择目录，或拖入 .exe、.lnk、文件夹",
                               "Choose a folder or drop .exe, .lnk or folders",
                               "フォルダーを選択するか .exe、.lnk をドロップ"));
    QPushButton folder(Ui("目录…", "Folder…", "フォルダー…")), file(Ui("文件…", "File…", "ファイル…")),
        scan(Ui("扫描", "Scan", "スキャン"));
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
    QCheckBox steam(Ui("读取 Steam 清单", "Steam manifests", "Steam 情報"));
    QLineEdit ignore;
    ignore.setPlaceholderText(Ui("忽略文件名或目录名，用分号分隔",
                                 "Ignore file or folder names separated by semicolons",
                                 "除外するファイル名やフォルダー名をセミコロンで区切る"));
    options->addWidget(new QLabel(Ui("子目录深度", "Depth", "深さ")));
    options->addWidget(&depth);
    options->addSpacing(12);
    options->addWidget(&ignore, 1);
    options->addWidget(&steam);
    layout->addLayout(options);

    auto* monitors = new QHBoxLayout;
    QComboBox saved;
    saved.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    saved.setPlaceholderText(Ui("选择监听目录查看待确认的程序", "Choose a watched folder to review programs",
                                "監視フォルダーを選択して確認"));
    QPushButton watch(Ui("监听当前目录", "Watch this folder", "監視する")),
        unwatch(Ui("取消监听", "Stop watching", "監視解除"));
    monitors->addWidget(&saved, 1);
    monitors->addWidget(&watch);
    monitors->addWidget(&unwatch);
    layout->addLayout(monitors);

    QTableWidget table(0, 5);
    table.setHorizontalHeaderLabels(QStringList() << Ui("作品标题", "Title", "タイトル")
                                                  << Ui("版本", "Edition", "バージョン")
                                                  << Ui("识别结果", "Detection", "判定")
                                                  << Ui("程序路径", "Program path", "プログラムのパス")
                                                  << Ui("登记结果", "Result", "結果"));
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
    QLabel status(
        Ui("仅扫描指定位置。双击修改标题和版本，按住 Ctrl 或 Shift 选择多行。",
           "Only the selected location is scanned. Double-click to edit. Use Ctrl or Shift to select rows.",
           "指定場所のみ検索。ダブルクリックで編集、Ctrl または Shift で複数選択。"));
    status.setTextFormat(Qt::PlainText);
    status.setWordWrap(true);
    layout->addWidget(&status);
    auto* actions = new QHBoxLayout;
    QComboBox target;
    target.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    target.addItem(
        Ui("为每个选中程序新建作品", "New game for each program", "各プログラムを新規作品として登録"));
    for (const auto& game : std::get<Games>(games))
    {
        target.addItem(QString::fromStdString(game.title + "  ·  " + game.id),
                       QString::fromStdString(game.id));
        target.setItemData(target.count() - 1, static_cast<qlonglong>(game.revision), Qt::UserRole + 1);
    }
    QPushButton apply(Ui("确认导入所选", "Import selection", "選択項目を登録")),
        done(Ui("关闭", "Close", "閉じる"));
    apply.setObjectName("primary");
    actions->addWidget(new QLabel(Ui("登记到", "Link to", "登録先")));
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
                browse(QFileDialog::getExistingDirectory(
                    &dialog, Ui("选择要扫描的目录", "Choose folder to scan", "対象フォルダーを選択")));
            });
    connect(&file, &QPushButton::clicked, &dialog,
            [&]
            {
                browse(QFileDialog::getOpenFileName(
                    &dialog,
                    Ui("选择程序或快捷方式", "Choose program or shortcut",
                       "プログラムまたはショートカットを選択"),
                    QString(),
                    Ui("启动程序 (*.exe *.lnk)", "Programs (*.exe *.lnk)", "プログラム (*.exe *.lnk)"),
                    nullptr, QFileDialog::DontResolveSymlinks));
            });
    connect(&table, &QTableWidget::itemSelectionChanged, &dialog, updateAction);
    connect(&target, &QComboBox::currentIndexChanged, &dialog, updateAction);
    const auto invalidate = [&]
    {
        table.setRowCount(0);
        status.setText(Ui("扫描条件已变更，请重新扫描。", "Options changed. Scan again.",
                          "条件が変わりました。再スキャンしてください。"));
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
            const auto summary =
                item.state == "ready"
                    ? QString(Ui("%1 项待确认", "%1 pending", "%1 件確認待ち")).arg(item.pending.size())
                : item.state == "pending" ? QString(Ui("等待扫描", "Waiting", "待機中"))
                                          : QString(Ui("目录不可用", "Folder unavailable", "利用不可"));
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
                        status.setText(Ui("已开始持续监听，发现的新程序需手动确认。",
                                          "Monitoring started. Confirm new programs before adding.",
                                          "監視を開始しました。新しいプログラムの登録には確認が必要です。"));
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
                    status.setText(Ui("已取消该目录的监听，已登记的作品将保留。",
                                      "Monitoring stopped. Existing games are kept.",
                                      "監視を停止しました。登録済みの作品は保持されます。"));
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
                status.setText(Ui("正在读取目录…", "Reading folder…", "読み込み中…"));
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
                            const auto values =
                                QStringList()
                                << QString::fromStdString(c.title) << QString::fromStdString(c.edition)
                                << QString::fromStdString(reason) << QString::fromStdString(c.executable)
                                << (used ? Ui("已登记", "Registered", "登録済み")
                                    : c.matching_games.empty()
                                        ? Ui("待确认", "Pending", "確認待ち")
                                        : Ui("有同名作品", "Matching title", "同名の作品あり"));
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
                            QString(Ui("发现 %1 个程序，跳过 %2 项。可编辑标题、版本，关联已有作品时请单选。",
                                       "%1 programs, %2 skipped. Edit titles or editions. Select one to link "
                                       "to an existing game.",
                                       "%1 件検出、%2 "
                                       "件スキップ。タイトルとバージョンを編集できます。既存作品への登録は単"
                                       "一選択してください。"))
                                .arg(candidates.size())
                                .arg(found.skipped.size()));
                        if (!found.steam_libraries.empty())
                        {
                            QStringList roots;
                            for (const auto& name : found.steam_libraries)
                            {
                                roots << QString::fromStdString(name);
                            }
                            status.setText(
                                status.text() +
                                Ui("\n清单中的库 · ", "\nManifest libraries · ", "\nライブラリ · ") +
                                roots.join("   "));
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
                cell->setText(target.currentIndex() == 0 ? Ui("已新建", "Added", "追加済み")
                                                         : Ui("已关联", "Linked", "登録済み"));
                ++success;
                for (int col = 0; col < table.columnCount(); ++col)
                {
                    table.item(row, col)->setFlags(Qt::NoItemFlags);
                }
            }
            table.clearSelection();
            status.setText(QString(Ui("已登记 %1 项，未登记 %2 项。", "%1 registered, %2 skipped.",
                                      "%1 件登録、%2 件スキップ。"))
                               .arg(success)
                               .arg(rows.size() - success));
        });
    updateAction();
    dialog.exec();
    if (!selected.empty())
    {
        collection_.clear();
        developer_.clear();
        ClearFilters();
        Refresh(selected);
    }
}
