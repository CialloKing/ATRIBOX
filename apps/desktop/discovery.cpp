#include "application/discovery.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "batch_metadata.hpp"
#include "library_window.hpp"
#include "program.hpp"
#include "subject.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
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
        if (file.isDir() || CanScanProgram(file))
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
    dialog.resize(1120, 620);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(14);
    auto* location = new QHBoxLayout;
    QLineEdit path(root);
    path.setPlaceholderText(ScanHint());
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

#ifdef Q_OS_WIN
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
#endif

    QComboBox target;
    QTableWidget table(0, 6);
    table.setObjectName("scanResults");
    table.setHorizontalHeaderLabels(
        QStringList() << Ui("作品标题", "Title", "タイトル") << Ui("版本", "Edition", "バージョン")
                      << Ui("识别结果", "Detection", "判定")
                      << Ui("程序路径", "Program path", "プログラムのパス")
                      << Ui("登记结果", "Result", "結果") << Ui("登记到", "Link to", "登録先"));
    table.horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table.verticalHeader()->hide();
    table.verticalHeader()->setDefaultSectionSize(38);
    table.setWordWrap(false);
    table.setTextElideMode(Qt::ElideMiddle);
    table.setShowGrid(false);
    table.setColumnWidth(0, 170);
    table.setColumnWidth(2, 170);
    table.setColumnWidth(4, 175);
    table.setColumnWidth(5, 170);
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
    QPushButton change(Ui("更换程序…", "Change program…", "プログラム変更…")),
        match(Ui("联网匹配所选…", "Match selected…", "選択分を照合…")),
        local(Ui("仅本地添加", "Local only", "ローカルのみ"));
    match.setObjectName("matchSelection");
    actions->addWidget(&change);
    actions->addWidget(&match);
    actions->addWidget(&local);
    actions->addStretch();
    // 每行选择登记目标，共享可见作品和最新修订，避免重复复制整个游戏库。
    target.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    target.addItem(Ui("新建作品", "New game", "新規作品"));
    for (const auto& game : std::get<Games>(games))
    {
        target.addItem(QString::fromStdString(game.title + "  ·  " + game.id),
                       QString::fromStdString(game.id));
        target.setItemData(target.count() - 1, static_cast<qlonglong>(game.revision), Qt::UserRole + 1);
    }
    QPushButton apply(Ui("确认导入所选", "Import selection", "選択項目を登録")),
        done(Ui("关闭", "Close", "閉じる"));
    apply.setObjectName("primary");
    actions->addWidget(&apply);
    actions->addWidget(&done);
    layout->addLayout(actions);

    std::vector<Candidate> candidates;
    std::map<int, BatchItem> reviews;
    std::string selected;
    const auto updateAction = [&]
    {
        const auto count = table.isEnabled() ? table.selectionModel()->selectedRows().size() : 0;
        apply.setEnabled(count > 0);
        change.setEnabled(count == 1);
        match.setEnabled(count > 0);
        local.setEnabled(count > 0);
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
                    &dialog, Ui("选择游戏程序", "Choose game program", "ゲームプログラムの選択"), QString(),
                    ScanFilter(), nullptr, QFileDialog::DontResolveSymlinks));
            });
    connect(&table, &QTableWidget::itemSelectionChanged, &dialog, updateAction);
    const auto setResult = [&](int row, const QString& text)
    {
        auto* cell = table.item(row, 4);
        cell->setText(text);
        cell->setToolTip(text.toHtmlEscaped());
    };
    const auto localOnly = [&](int row)
    {
        reviews.erase(row);
        setResult(row, Ui("仅本地 · 待确认", "Local · pending", "ローカル・要確認"));
    };
    connect(&table, &QTableWidget::cellChanged, &dialog,
            [&](int row, int column)
            {
                if (column < 2 && table.item(row, 4) && reviews.contains(row))
                {
                    // 修改检索依据后不能沿用旧候选，也不能静默降级成本地添加。
                    reviews[row] = BatchItem();
                    setResult(row, Ui("请重新匹配或选择仅本地", "Match again or select local only",
                                      "再照合またはローカルを選択"));
                }
            });
    connect(&local, &QPushButton::clicked, &dialog,
            [&]
            {
                for (const auto& index : table.selectionModel()->selectedRows())
                {
                    localOnly(index.row());
                }
            });
    connect(&match, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto rows = table.selectionModel()->selectedRows();
                std::vector<BatchItem> items;
                for (const auto& index : rows)
                {
                    const auto row = index.row();
                    auto& item = items.emplace_back();
                    item.title = table.item(row, 0)->text().trimmed().toStdString();
                    item.edition = table.item(row, 1)->text().trimmed().toStdString();
                    item.context = table.item(row, 3)->text() + "\n" + table.item(row, 1)->text() + " · " +
                                   table.item(row, 2)->text();
                }
                if (!ReviewBatch(&dialog, library_, items, false))
                {
                    return;
                }
                for (qsizetype i = 0; i < rows.size(); ++i)
                {
                    auto& item = items[i];
                    const auto row = rows[i].row();
                    QStringList summary;
                    for (const auto& subject : item.confirmed)
                    {
                        summary << SourceName(subject.source) + " · " +
                                       QString::fromStdString(subject.external_id);
                    }
                    setResult(row, summary.empty() ? item.result : summary.join(" / "));
                    reviews[row] = std::move(item);
                }
                status.setText(Ui("未勾选或失败的候选不会登记。需要离线添加时选择“仅本地添加”。",
                                  "Unchecked or failed matches stay out. Choose Local only to add offline.",
                                  "未確認・失敗分は登録しません。オフライン登録はローカルのみを選択。"));
            });
    connect(
        &change, &QPushButton::clicked, &dialog,
        [&]
        {
            const int row = table.selectionModel()->selectedRows().front().row();
            const auto program =
                QFileDialog::getOpenFileName(&dialog, change.text(), table.item(row, 3)->text(), ScanFilter(),
                                             nullptr, QFileDialog::DontResolveSymlinks);
            if (program.isEmpty())
            {
                return;
            }
            ScanOptions request;
            request.root = FilePath(program);
            auto result = Discover(library_, request);
            if (const auto* error = std::get_if<Error>(&result))
            {
                status.setText(QString::fromStdString(error->message));
                return;
            }
            auto& found = std::get<ScanResult>(result).candidates;
            if (found.size() != 1 || !found.front().installation_id.empty())
            {
                status.setText(
                    Ui("程序已登记或不可用", "Already installed or unavailable", "登録済みまたは利用不可"));
                return;
            }
            auto& candidate = candidates.at(row);
            candidate = std::move(found.front());
            table.item(row, 0)->setText(QString::fromStdString(candidate.title));
            table.item(row, 1)->setText(QString::fromStdString(candidate.edition));
            table.item(row, 2)->setText(QString::fromStdString(candidate.reason + " " + candidate.engine));
            table.item(row, 3)->setText(QString::fromStdString(candidate.executable));
            table.item(row, 3)->setToolTip(table.item(row, 3)->text().toHtmlEscaped());
            localOnly(row);
        });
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
#ifdef Q_OS_WIN
        unwatch.setEnabled(enabled && saved.currentIndex() >= 0);
#endif
        updateAction();
    };
    const auto readOptions = [&]
    {
        ScanOptions request;
        request.root = FilePath(path.text().trimmed());
        request.depth = depth.value();
        request.steam = steam.isChecked();
        for (const auto& name : ignore.text().split(';', Qt::SkipEmptyParts))
        {
            request.ignore.push_back(name.trimmed().toStdString());
        }

        return request;
    };
#ifdef Q_OS_WIN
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
            saved.addItem(summary + "  ·  " + PathText(item.options.root), QString::fromStdString(item.id));
        }
        saved.setCurrentIndex(-1);
        unwatch.setEnabled(false);
    };
    connect(&saved, &QComboBox::activated, &dialog,
            [&](int index)
            {
                const auto& item = roots.at(index).options;
                path.setText(PathText(item.root));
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
#endif
    connect(&done, &QPushButton::clicked, &dialog, &QDialog::accept);
    connect(&scan, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto request = readOptions();
                reviews.clear();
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
                            auto* destination = new QComboBox;
                            destination->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                            destination->setModel(target.model());
                            destination->setCurrentIndex(0);
                            destination->setEnabled(c.installation_id.empty());
                            table.setCellWidget(i, 5, destination);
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
                            auto* targetCell = new QTableWidgetItem;
                            targetCell->setFlags(used ? Qt::NoItemFlags
                                                      : Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                            table.setItem(i, 5, targetCell);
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
                            QString(Ui("发现 %1 个程序，跳过 %2 项。可编辑标题、版本，逐行选择登记目标。",
                                       "%1 programs, %2 skipped. Edit titles or editions and choose a "
                                       "destination per row.",
                                       "%1 件検出、%2 "
                                       "件スキップ。タイトルとバージョンを編集できます。登録先は行ごとに選択"
                                       "してください。"))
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
    connect(&apply, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto rows = table.selectionModel()->selectedRows();
                int added = 0, linked = 0, failed = 0, pending = 0;
                const auto enabled = [&](int row)
                {
                    return table.item(row, 0)->flags().testFlag(Qt::ItemIsEnabled);
                };
                for (int i = 0; i < table.rowCount(); ++i)
                {
                    if (enabled(i) && !table.selectionModel()->isRowSelected(i))
                    {
                        setResult(i, Ui("已跳过", "Skipped", "スキップ"));
                    }
                }
                for (const auto& index : rows)
                {
                    const auto row = index.row();
                    const auto& c = candidates.at(row);
                    if (!c.installation_id.empty() || !enabled(row))
                    {
                        continue;
                    }
                    const auto found = reviews.find(row);
                    const auto* review = found == reviews.end() ? nullptr : &found->second;
                    if (review && review->confirmed.empty())
                    {
                        ++pending;
                        setResult(row, Ui("待确认 · 重新匹配或仅本地", "Pending · match or use local only",
                                          "要確認・再照合またはローカル"));
                        continue;
                    }
                    auto* destination = qobject_cast<QComboBox*>(table.cellWidget(row, 5));
                    const bool create = destination->currentIndex() == 0;
                    const auto title = table.item(row, 0)->text().trimmed();
                    if (create && target.findText(title + "  ·  ", Qt::MatchStartsWith) > 0 &&
                        QMessageBox::question(
                            &dialog, brandName,
                            QString(Ui("已有同名作品“%1”。仍要另建作品吗？", "Create another game named %1?",
                                       "同名の作品 %1 を新規登録しますか？"))
                                .arg(title.toHtmlEscaped()),
                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
                    {
                        ++pending;
                        setResult(row, Ui("同名 · 待确认", "Namesake · pending", "同名・要確認"));
                        continue;
                    }
                    const auto edition = table.item(row, 1)->text().toStdString();
                    const auto program = FromUtf8(c.executable);
                    const Subjects none;
                    const auto& subjects = review ? review->confirmed : none;
                    const auto result =
                        create ? library_.Add(title.toStdString(), edition, program, c.steam_app_id, subjects)
                               : library_.Install(destination->currentData().toString().toStdString(),
                                                  edition, program,
                                                  destination->currentData(Qt::UserRole + 1).toLongLong(),
                                                  c.steam_app_id, subjects);
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        setResult(row, QString::fromStdString(error->message));
                        ++failed;
                        continue;
                    }
                    const auto& game = std::get<Game>(result);
                    selected = game.id;
                    if (create)
                    {
                        ++added;
                        target.addItem(QString::fromStdString(game.title + "  ·  " + game.id),
                                       QString::fromStdString(game.id));
                    }
                    else
                    {
                        ++linked;
                    }
                    target.setItemData(create ? target.count() - 1 : destination->currentIndex(),
                                       static_cast<qlonglong>(game.revision), Qt::UserRole + 1);
                    setResult(row, create ? Ui("已新建", "Added", "追加済み")
                                          : Ui("已关联", "Linked", "登録済み"));
                    if (create && review && !review->cover.isNull() &&
                        !SaveCover(directory_, QString::fromStdString(game.id), review->cover))
                    {
                        setResult(row, Ui("已新建 · 展示封面保存失败", "Added · cover not saved",
                                          "追加済み・表紙未保存"));
                    }
                    reviews.erase(row);
                    destination->setEnabled(false);
                    for (int col = 0; col < table.columnCount(); ++col)
                    {
                        table.item(row, col)->setFlags(Qt::NoItemFlags);
                    }
                }
                table.clearSelection();
                status.setText(QString(Ui("新增 %1 · 关联 %2 · 跳过 %3 · 待确认 %4 · 失败 %5",
                                          "Added %1 · linked %2 · skipped %3 · pending %4 · failed %5",
                                          "追加 %1・登録 %2・除外 %3・要確認 %4・失敗 %5"))
                                   .arg(added)
                                   .arg(linked)
                                   .arg(table.rowCount() - added - linked - pending - failed)
                                   .arg(pending)
                                   .arg(failed));
            });
    updateAction();
    if (!root.isEmpty())
    {
        scan.click();
    }
    dialog.exec();
    if (!selected.empty())
    {
        collection_.clear();
        developer_.clear();
        ClearFilters();
        Refresh(selected);
    }
}
