#include "application/discovery.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "batch_metadata.hpp"
#include "components/widgets.hpp"
#include "history.hpp"
#include "library_window.hpp"
#include "path_dialog.hpp"
#include "program.hpp"
#include "subject.hpp"
#include "ui.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

using namespace atri;

namespace
{
QComboBox* ProgramChoices(const Candidate& item)
{
    auto* choices = new QComboBox;
    choices->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    const auto selected = QString::fromStdString(item.executable);
    const QFileInfo file(selected);
    choices->setPlaceholderText(file.dir().dirName() + "  ·  " +
                                QString(Ui("%1 个程序", "%1 programs", "%1 件")).arg(item.programs.size()));
    choices->setToolTip(QDir::toNativeSeparators(file.absolutePath()).toHtmlEscaped());
    for (const auto& program : item.programs)
    {
        const auto full = QString::fromStdString(program);
        choices->addItem(
            item.steam_app_id.empty() ? QFileInfo(full).fileName() : QDir::toNativeSeparators(full), full);
        choices->setItemData(choices->count() - 1, full.toHtmlEscaped(), Qt::ToolTipRole);
    }
    if (item.requires_selection)
    {
        choices->setCurrentIndex(-1);
    }
    else
    {
        choices->setCurrentIndex(choices->findData(selected));
        choices->setToolTip(selected.toHtmlEscaped());
    }
    return choices;
}

QString Detection(const Candidate& item)
{
    const auto reason = item.requires_selection
                            ? Ui("请选择启动程序", "Choose program", "起動プログラムを選択")
                            : QString::fromStdString(item.reason);
    if (!item.steam_app_id.empty())
    {
        return "Steam " + QString::fromStdString(item.steam_app_id) + "  " + reason;
    }
    return item.requires_selection || item.engine.empty()
               ? reason
               : reason + "  " + QString::fromStdString(item.engine);
}

QString TargetLabel(const Game& game)
{
    auto label = QString::fromStdString(game.title) + "  ·  ";
    QStringList ids;
    for (const auto& edition : game.editions)
    {
        for (const auto& installation : edition.installations)
        {
            if (!installation.steam_app_id.empty())
            {
                ids << QString::fromStdString(installation.steam_app_id);
            }
        }
    }
    ids.removeDuplicates();
    if (!ids.empty())
    {
        label += "Steam " + ids.join(", ") + "  ·  ";
    }
    return label + QString::fromStdString(game.id);
}

QString ChooseEdition(QWidget* parent, const Game& game, const QString& app, const QString& proposed)
{
    QStringList editions;
    for (const auto& edition : game.editions)
    {
        editions << QString::fromStdString(edition.name);
    }
    if (!editions.contains(proposed))
    {
        editions.prepend(proposed);
    }
    if (editions.size() == 1)
    {
        return proposed;
    }
    // 取消时 Qt 仍可能返回默认项，必须分别核对确认状态。
    bool accepted = false;
    const auto selected =
        QInputDialog::getItem(parent, Ui("选择版本", "Choose edition", "バージョンを選択"),
                              QString::fromStdString(game.title).toHtmlEscaped() + "  ·  Steam " + app,
                              editions, static_cast<int>(editions.indexOf(proposed)), false, &accepted);
    return accepted ? selected : QString();
}
} // namespace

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
        if (!url.isLocalFile())
        {
            continue;
        }
        const QFileInfo file(url.toLocalFile());
        if (file.isDir() || CanScanProgram(file))
        {
            AddGame(file.filePath());
        }
    }
}

void LibraryWindow::Scan(const QString& root, bool steamMode)
{
    auto games = library_.List();
    if (const auto* error = std::get_if<Error>(&games))
    {
        Report(*error);
        return;
    }
    PathDialog dialog(this);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(Ui("扫描与导入", "Scan and import", "スキャンと登録"));
    dialog.resize(1120, 620);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(14);
    auto* location = new QHBoxLayout;
    auto& path = dialog.path;
    path.setText(root);
    path.setPlaceholderText(Ui("选择或拖入游戏库目录", "Choose or drop a library folder",
                               "ライブラリフォルダーを選択またはドロップ"));
    QPushButton folder(Ui("目录…", "Folder…", "フォルダー…")), file(Ui("文件…", "File…", "ファイル…")),
        scan(Ui("仅扫描", "Scan only", "スキャンのみ")),
        quick(Ui("扫描并匹配", "Scan and match", "スキャンして照合"));
    quick.setObjectName("scanAndMatch");
    quick.setToolTip(Ui("扫描后自动联网匹配已选定启动程序的新作品，核对后再导入。",
                        "Look up new games with a selected program online. Review before importing.",
                        "起動プログラムが決まった新規作品をオンラインで検索し、確認後に登録します。"));
    QComboBox provider;
    provider.setObjectName("scanSource");
    for (const auto& site : MetadataSources())
    {
        if (BatchSourceAvailable(site.key))
        {
            provider.addItem(SourceName(site.key), site.key);
        }
    }
    provider.addItem(Ui("自选多站…", "Choose sites…", "サイトを選択…"), "mixed");
    SelectMetadataSource(provider,
                         settings_.value("scan/source", settings_.value("import/source")).toString());
    auto preferredSource = provider.currentData().toString();
    bool automaticSource = true;
    location->addWidget(&path, 1);
    location->addWidget(&folder);
    location->addWidget(&file);
    location->addWidget(&scan);
    location->addSpacing(12);
    location->addWidget(new QLabel(Ui("资料来源", "Source", "情報源")));
    location->addWidget(&provider);
    location->addWidget(&quick);
    scan.setDefault(true);
    scan.setObjectName("scanLibrary");
    layout->addLayout(location);
    auto* options = new QHBoxLayout;
    QSpinBox depth;
    depth.setObjectName("scanDepth");
    depth.setRange(0, 32);
    depth.setValue(ScanOptions().depth);
    QCheckBox steam(Ui("读取 Steam 清单", "Steam manifests", "Steam 情報"));
    QCheckBox includeTools(Ui("显示全部程序", "Show all programs", "すべてのプログラムを表示"));
    includeTools.setObjectName("scanIncludeTools");
    includeTools.setToolTip(Ui("本次扫描也列出疑似维护工具，需手动选择。",
                               "Include maintenance tools in this scan for manual selection.",
                               "今回のスキャンでは保守ツールも手動選択できます。"));
    QCheckBox otherLibraries(Ui("扫描清单中的其他库", "Scan other listed libraries", "他のライブラリも検索"));
    otherLibraries.setVisible(false);
    otherLibraries.setObjectName("otherSteamLibraries");
    steam.setObjectName("steamManifests");
    connect(&provider, &QComboBox::activated, &dialog,
            [&]
            {
                automaticSource = false;
                if (!steam.isChecked())
                {
                    preferredSource = provider.currentData().toString();
                    settings_.setValue("scan/source", preferredSource);
                }
            });
    QLineEdit ignore;
    ignore.setPlaceholderText(Ui("忽略文件名或目录名，用分号分隔",
                                 "Ignore file or folder names separated by semicolons",
                                 "除外するファイル名やフォルダー名をセミコロンで区切る"));
    options->addWidget(new QLabel(Ui("子目录深度", "Depth", "深さ")));
    options->addWidget(&depth);
    options->addSpacing(12);
    options->addWidget(&ignore, 1);
    options->addWidget(&includeTools);
    options->addWidget(&steam);
    options->addWidget(&otherLibraries);
    layout->addLayout(options);

#ifdef Q_OS_WIN
    auto* monitors = new QHBoxLayout;
    QComboBox saved;
    saved.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    saved.setPlaceholderText(Ui("选择监听目录，再点击“仅扫描”查看待确认的作品",
                                "Choose a watched folder, then click Scan only",
                                "監視フォルダーを選択してスキャン"));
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
                      << Ui("启动程序", "Game executable", "起動プログラム")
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
    QLabel status(Ui("每个目录列为一部作品。请核对预选的启动程序，或从列表中选择。",
                     "Each folder is one game. Review the suggested program or choose one from the list.",
                     "1フォルダーにつき1作品を表示します。起動プログラムを確認または選択してください。"));
    status.setTextFormat(Qt::PlainText);
    status.setWordWrap(true);
    auto* feedback = new QHBoxLayout;
    QProgressBar scanning;
    scanning.setRange(0, 0);
    scanning.setMaximumWidth(140);
    scanning.hide();
    QElapsedTimer elapsed;
    QTimer clock;
    connect(&clock, &QTimer::timeout, &dialog,
            [&]
            {
                status.setText(
                    QString(Ui("正在读取目录… %1 秒", "Reading folders… %1 s", "読み込み中… %1 秒"))
                        .arg(elapsed.elapsed() / 1000.0, 0, 'f', 1));
            });
    feedback->addWidget(&scanning);
    feedback->addWidget(&status, 1);
    QCheckBox exceptions(Ui("只看待处理", "Needs review", "要確認のみ"));
    feedback->addWidget(&exceptions);
    layout->addLayout(feedback);
    auto* actions = new QHBoxLayout;
    QPushButton change(Ui("更换程序…", "Change program…", "プログラム変更…")), match,
        local(Ui("仅本地添加", "Local only", "ローカルのみ"));
    match.setObjectName("matchSelection");
    local.setObjectName("scanLocal");
    actions->addWidget(&change);
    actions->addWidget(&match);
    actions->addWidget(&local);
    actions->addStretch();
    // 每行选择登记目标，共享可见作品和最新修订，避免重复复制整个游戏库。
    target.setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    target.addItem(Ui("新建作品", "New game", "新規作品"));
    for (const auto& game : std::get<Games>(games))
    {
        target.addItem(TargetLabel(game), QString::fromStdString(game.id));
        target.setItemData(target.count() - 1, static_cast<qlonglong>(game.revision), Qt::UserRole + 1);
    }
    QPushButton apply, done(Ui("关闭", "Close", "閉じる"));
    apply.setObjectName("primary");
    SetRole(apply, desktop::ButtonRole::Primary);
    actions->addWidget(&apply);
    actions->addWidget(&done);
    layout->addLayout(actions);

    std::vector<Candidate> candidates;
    const auto updateSource = [&]
    {
        if (automaticSource)
        {
            const bool steamOnly = !candidates.empty() && preferredSource != "mixed" &&
                                   std::ranges::all_of(candidates, &Candidate::SuggestsSteam);
            SelectMetadataSource(provider, steam.isChecked() || steamOnly ? "steam" : preferredSource);
        }
    };
    std::map<int, BatchItem> reviews;
    std::string selected;
    QSet<int> offline;
    // 批量入口只采用用户明确勾选的关联或离线决定。疑似重复和已有目标逐行核对。
    const auto readyRow = [&](int row)
    {
        const auto& item = candidates.at(row);
        const auto* destination = qobject_cast<QComboBox*>(table.cellWidget(row, 5));
        return destination && destination->isEnabled() && destination->currentIndex() == 0 &&
               !item.Registered() && !item.executable.empty() && item.matching_games.empty() &&
               item.steam_games.empty() && !table.item(row, 0)->text().trimmed().isEmpty() &&
               (offline.contains(row) || (reviews.contains(row) && !reviews.at(row).confirmed.empty()));
    };
    const auto visibleRows = [&]
    {
        auto rows = table.selectionModel()->selectedRows();
        rows.removeIf(
            [&](const QModelIndex& index)
            {
                return table.isRowHidden(index.row());
            });
        return rows;
    };
    // 一键匹配只处理尚未决定的新作品，保留已核对的关联和仅本地的选择。
    const auto matchable = [&](int row)
    {
        const auto& c = candidates.at(row);
        const auto* title = table.item(row, 0);
        return title && title->flags().testFlag(Qt::ItemIsEnabled) && !table.isRowHidden(row) &&
               !c.Registered() && !c.executable.empty() && !c.auxiliary && !offline.contains(row) &&
               (!reviews.contains(row) || reviews.at(row).confirmed.empty());
    };
    const auto matchableRows = [&]
    {
        QModelIndexList rows;
        for (int row = 0; row < table.rowCount(); ++row)
        {
            if (matchable(row))
            {
                rows.append(table.model()->index(row, 0));
            }
        }
        return rows;
    };
    bool hasPending = false;
    QModelIndexList reviewedRows;
    const auto updateAction = [&]
    {
        const auto rows = visibleRows();
        const bool ready = table.isEnabled() && !rows.empty() &&
                           std::ranges::all_of(rows,
                                               [&](const QModelIndex& index)
                                               {
                                                   return !candidates.at(index.row()).executable.empty();
                                               });
        apply.setText(rows.empty()
                          ? QString(Ui("导入已核对项 (%1)", "Import reviewed (%1)", "確認済みを追加 (%1)"))
                                .arg(reviewedRows.size())
                          : QString(Ui("导入所选 (%1)", "Import selected (%1)", "選択項目を登録 (%1)"))
                                .arg(rows.size()));
        apply.setEnabled(rows.empty() ? table.isEnabled() && !reviewedRows.empty() : ready);
        change.setEnabled(table.isEnabled() && rows.size() == 1);
        match.setText(rows.empty() ? Ui("联网匹配全部待处理项…", "Match pending…", "未照合分を検索…")
                                   : Ui("联网匹配所选…", "Match selected…", "選択分を照合…"));
        match.setEnabled(ready || (table.isEnabled() && rows.empty() && hasPending));
        local.setEnabled(ready);
    };
    const auto filterRows = [&]
    {
        reviewedRows.clear();
        hasPending = false;
        for (int row = 0; row < table.rowCount(); ++row)
        {
            const bool ready = readyRow(row);
            if (ready)
            {
                reviewedRows.append(table.model()->index(row, 0));
            }
            const bool used = !table.item(row, 0)->flags().testFlag(Qt::ItemIsEnabled);
            table.setRowHidden(row, exceptions.isChecked() && (ready || used));
            hasPending |= matchable(row);
        }
        updateAction();
    };
    connect(&exceptions, &QCheckBox::toggled, &dialog,
            [&]
            {
                table.clearSelection();
                filterRows();
            });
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
        offline.remove(row);
        setResult(row, Ui("仅本地 · 待确认", "Local · pending", "ローカル・要確認"));
    };
    connect(&table, &QTableWidget::cellChanged, &dialog,
            [&](int row, int column)
            {
                if (column < 2 && offline.remove(row))
                {
                    filterRows();
                }
                if (column < 2 && table.item(row, 4) && reviews.contains(row))
                {
                    // 修改检索依据后不能沿用旧候选，也不能静默降级成本地添加。
                    reviews[row] = BatchItem();
                    filterRows();
                    setResult(row, Ui("请重新匹配或选择仅本地", "Match again or select local only",
                                      "再照合またはローカルを選択"));
                }
            });
    connect(&local, &QPushButton::clicked, &dialog,
            [&]
            {
                for (const auto& index : visibleRows())
                {
                    localOnly(index.row());
                    offline.insert(index.row());
                }
                if (exceptions.isChecked())
                {
                    table.clearSelection();
                }
                filterRows();
            });
    const auto matchRows = [&](const QModelIndexList& rows)
    {
        if (rows.empty())
        {
            return;
        }
        const QFileInfo rootInfo(path.text().trimmed());
        const auto scanRoot =
            rootInfo.isDir() ? FilePath(rootInfo.canonicalFilePath()) : std::filesystem::path();
        std::vector<BatchItem> items;
        for (const auto& index : rows)
        {
            const auto row = index.row();
            const auto& candidate = candidates.at(row);
            auto& item = items.emplace_back();
            item.title = table.item(row, 0)->text().trimmed().toStdString();
            item.edition = table.item(row, 1)->text().trimmed().toStdString();
            // 混合目录按行切换，不能让普通作品也发往 Steam，或覆盖用户指定的站点。
            item.preferSteam = automaticSource && provider.currentData() != "mixed" &&
                               provider.currentData() != "steam" && candidate.SuggestsSteam();
            if (!candidate.auxiliary && item.title == candidate.title)
            {
                item.program = FromUtf8(candidate.executable);
                item.scanRoot = scanRoot;
                item.steam = !candidate.steam_app_id.empty();
            }
            item.context = QString::fromStdString(candidate.executable) + "\n" + table.item(row, 1)->text() +
                           " · " + table.item(row, 2)->text();
        }
        const ImportSources sources(PreferredLanguage(settings_));
        if (!ReviewBatch(&dialog, library_, items, false, sources,
                         provider.currentData().toString().toStdString()))
        {
            return;
        }
        int matched = 0;
        for (qsizetype i = 0; i < rows.size(); ++i)
        {
            auto& item = items[i];
            const auto row = rows[i].row();
            QStringList summary;
            for (const auto& subject : item.confirmed)
            {
                summary << SourceName(subject.source) + " · " + QString::fromStdString(subject.external_id);
            }
            if (!item.confirmed.empty())
            {
                ++matched;
                // 确认后的资料标题属于本次匹配，不能触发手动改名时的清空逻辑。
                const QSignalBlocker block(&table);
                table.item(row, 0)->setText(QString::fromStdString(item.title));
            }
            setResult(row, summary.empty() ? item.result : summary.join(" / "));
            offline.remove(row);
            reviews[row] = std::move(item);
        }
        if (exceptions.isChecked())
        {
            table.clearSelection();
        }
        filterRows();
        status.setText(
            matched > 0
                ? QString(Ui("本次已核对 %1 项。选中行可单独导入，清空选择可导入全部已核对项。",
                             "Reviewed %1. Select rows to import them, or clear the selection to import all "
                             "reviewed games.",
                             "%1 件を確認しました。選択を解除すると確認済みの全件を登録できます。"))
                      .arg(matched)
                : Ui("请核对登记目标。未匹配的作品可以修改标题重试，或选择“仅本地添加”。",
                     "Check the destination. For unmatched games, edit the title and retry or choose Local "
                     "only.",
                     "登録先を確認し、未照合の作品はタイトルを編集して再検索するか、ローカルのみを選択してく"
                     "ださい。"));
    };
    connect(&match, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto rows = visibleRows();
                matchRows(rows.empty() ? matchableRows() : rows);
            });
    QString scanSummary;
    const auto showSummary = [&]
    {
        const auto pending = std::ranges::count(candidates, true, &Candidate::requires_selection);
        status.setText(
            QString(Ui("发现 %1 个候选，%2 项需选择启动程序。", "%1 candidates, %2 need a program. ",
                       "%1 件検出、%2 件は起動プログラムの選択が必要です。"))
                .arg(candidates.size())
                .arg(pending) +
            scanSummary);
    };
    const auto selectProgram = [&](int row, const QString& program, bool fromList)
    {
        const auto unavailable =
            Ui("程序已登记或不可用", "Already installed or unavailable", "登録済みまたは利用不可");
        if (!CanScanProgram(QFileInfo(program)))
        {
            status.setText(unavailable);
            return false;
        }
        ScanOptions request;
        request.root = FilePath(program);
        auto result = Discover(library_, request);
        if (const auto* error = std::get_if<Error>(&result))
        {
            status.setText(ErrorText(*error));
            return false;
        }
        auto& found = std::get<ScanResult>(result).candidates;
        if (found.size() != 1 || !found.front().installation_id.empty() ||
            (fromList && found.front().executable != program.toStdString()))
        {
            status.setText(unavailable);
            return false;
        }
        auto& candidate = candidates.at(row);
        const auto title = table.item(row, 0)->text().trimmed();
        const bool edited = !title.isEmpty() && title.toStdString() != candidate.title;
        auto& next = found.front();
        const bool listed =
            std::ranges::find(candidate.programs, next.executable) != candidate.programs.end();
        if (listed)
        {
            // 单文件识别不知道原来的扫描目录，换同组程序时沿用作品标题和关联建议。
            if (!candidate.auxiliary || !candidate.steam_app_id.empty())
            {
                next.title = candidate.title;
                next.matching_games = candidate.matching_games;
            }
            // 只有原清单列出的程序可以沿用 Steam 的安装信息。
            if (!candidate.steam_app_id.empty())
            {
                next.steam_app_id = candidate.steam_app_id;
                next.edition = candidate.edition;
                next.steam_games = candidate.steam_games;
            }
            next.programs = std::move(candidate.programs);
        }
        candidate = std::move(next);
        updateSource();
        auto* choices = qobject_cast<QComboBox*>(table.cellWidget(row, 3));
        const auto pathText = QString::fromStdString(candidate.executable);
        if (choices && listed)
        {
            choices->setCurrentIndex(choices->findData(pathText));
            choices->setToolTip(pathText.toHtmlEscaped());
        }
        else
        {
            table.removeCellWidget(row, 3);
        }
        table.item(row, 3)->setText(pathText);
        table.item(row, 3)->setToolTip(pathText.toHtmlEscaped());
        localOnly(row);
        if (!edited || !listed)
        {
            table.item(row, 0)->setText(QString::fromStdString(candidate.title));
        }
        table.item(row, 1)->setText(QString::fromStdString(candidate.edition));
        table.item(row, 2)->setText(Detection(candidate));
        table.item(row, 2)->setToolTip(table.item(row, 2)->text().toHtmlEscaped());
        for (int col = 0; col < 2; ++col)
        {
            auto* cell = table.item(row, col);
            cell->setFlags(cell->flags() | Qt::ItemIsEditable);
        }
        filterRows();
        showSummary();
        return true;
    };
    connect(&change, &QPushButton::clicked, &dialog,
            [&]
            {
                const int row = visibleRows().front().row();
                const auto& item = candidates.at(row);
                const auto& initial = item.executable.empty() ? item.programs.front() : item.executable;
                const auto program =
                    QFileDialog::getOpenFileName(&dialog, change.text(), QString::fromStdString(initial),
                                                 ScanFilter(), nullptr, QFileDialog::DontResolveSymlinks);
                if (!program.isEmpty())
                {
                    selectProgram(row, program, false);
                }
            });
    const auto addChoices = [&](int row, Candidate& item)
    {
        auto* choices = ProgramChoices(item);
        if (item.requires_selection)
        {
            // 有歧义时保留标题预览，未选择程序前禁止登记或联网匹配。
            item.executable.clear();
        }
        table.setCellWidget(row, 3, choices);
        connect(choices, &QComboBox::activated, &dialog,
                [&, row, choices]
                {
                    const auto current = QString::fromStdString(candidates.at(row).executable);
                    const auto picked = choices->currentData().toString();
                    if (picked != current && !selectProgram(row, picked, true))
                    {
                        choices->setCurrentIndex(choices->findData(current));
                        return;
                    }
                    if (!table.selectionModel()->isRowSelected(row))
                    {
                        table.selectRow(row);
                    }
                });
    };
    const auto invalidate = [&]
    {
        hasPending = false;
        reviewedRows.clear();
        table.setRowCount(0);
        candidates.clear();
        updateSource();
        status.setToolTip({});
        updateAction();
        status.setText(Ui("选择“扫描并匹配”联网查找资料，或“仅扫描”离线查看清单。",
                          "Scan and match searches online. Scan only keeps the list offline.",
                          "「スキャンして照合」はオンライン検索、「スキャンのみ」はオフラインです。"));
    };
    connect(&path, &QLineEdit::textChanged, &dialog, invalidate);
    connect(&ignore, &QLineEdit::textChanged, &dialog, invalidate);
    connect(&depth, &QSpinBox::valueChanged, &dialog, invalidate);
    connect(&includeTools, &QCheckBox::toggled, &dialog, invalidate);
    connect(&steam, &QCheckBox::toggled, &dialog,
            [&](bool checked)
            {
                automaticSource = true;
                otherLibraries.setChecked(false);
                otherLibraries.setVisible(checked);
                invalidate();
            });
    connect(&otherLibraries, &QCheckBox::toggled, &dialog, invalidate);
#ifdef Q_OS_WIN
    connect(&otherLibraries, &QCheckBox::toggled, &watch, &QPushButton::setDisabled);
#endif
    const auto setControls = [&](bool enabled)
    {
        for (auto* control : dialog.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        {
            if (control != &done && control != &status && control != &apply && control != &scanning)
            {
                control->setEnabled(enabled);
            }
        }
#ifdef Q_OS_WIN
        watch.setEnabled(enabled && !otherLibraries.isChecked());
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
        request.all_steam_libraries = otherLibraries.isChecked();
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
                includeTools.setChecked(false);
                otherLibraries.setChecked(false);
                QStringList excludes;
                for (const auto& name : item.ignore)
                {
                    excludes << QString::fromStdString(name);
                }
                ignore.setText(excludes.join(";"));
                unwatch.setEnabled(true);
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
                        filterRows();
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            Report(*error);
                            return;
                        }
                        reload();
                        status.setText(
                            Ui("已开始持续监听，发现的新游戏目录需手动确认。",
                               "Monitoring started. Confirm new game folders before adding.",
                               "監視を開始しました。新しいゲームフォルダーの登録には確認が必要です。"));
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
    const auto startScan = [&](bool online)
    {
        auto request = readOptions();
        request.include_tools = includeTools.isChecked();
        hasPending = false;
        reviewedRows.clear();
        reviews.clear();
        offline.clear();
        elapsed.start();
        clock.start(150);
        scanning.show();
        table.setRowCount(0);
        status.setToolTip({});
        setControls(false);
        status.setText(Ui("正在读取目录…", "Reading folder…", "読み込み中…"));
        RunAsync(
            dialog,
            [library = library_, request]
            {
                return Discover(library, request);
            },
            [&, online](Result<ScanResult> result)
            {
                scanning.hide();
                clock.stop();
                setControls(true);
                if (const auto* error = std::get_if<Error>(&result))
                {
                    status.setText(ErrorText(*error));
                    return;
                }
                auto& found = std::get<ScanResult>(result);
                candidates = std::move(found.candidates);
                updateSource();
                table.setRowCount(static_cast<int>(candidates.size()));
                for (int i = 0; i < table.rowCount(); ++i)
                {
                    auto& c = candidates[i];
                    const bool used = c.Registered();
                    auto* destination = new QComboBox;
                    destination->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
                    destination->setModel(target.model());
                    int suggested = 0;
                    if (!c.steam_app_id.empty())
                    {
                        destination->setPlaceholderText(Ui("请选择作品", "Choose a game", "作品を選択"));
                        if (c.steam_games.size() == 1)
                        {
                            suggested = target.findData(QString::fromStdString(c.steam_games.front()));
                        }
                        else if (used || !c.matching_games.empty() || !c.steam_games.empty())
                        {
                            suggested = -1;
                        }
                    }
                    destination->setCurrentIndex(suggested);
                    destination->setEnabled(!used);
                    table.setCellWidget(i, 5, destination);
                    connect(destination, &QComboBox::activated, &dialog, filterRows);
                    if (!used && (c.requires_selection || c.programs.size() > 1))
                    {
                        addChoices(i, c);
                    }
                    const auto values =
                        QStringList()
                        << QString::fromStdString(c.title) << QString::fromStdString(c.edition)
                        << Detection(c) << QString::fromStdString(c.executable)
                        << (!c.steam_installations.empty() && c.installation_id.empty()
                                ? Ui("AppID 已登记，请核对路径", "Known AppID, check path",
                                     "登録済みの AppID・パスを確認")
                            : used            ? Ui("已登记", "Registered", "登録済み")
                            : c.title.empty() ? Ui("请填写作品标题", "Enter a title", "タイトルを入力")
                            : !c.steam_games.empty()
                                ? Ui("AppID 匹配，待确认", "AppID match, pending", "AppID 一致・要確認")
                            : c.matching_games.empty()
                                ? Ui("待确认", "Pending", "確認待ち")
                                : Ui("有同名作品", "Matching title", "同名の作品あり"));
                    auto* targetCell = new QTableWidgetItem;
                    targetCell->setFlags(used ? Qt::NoItemFlags : Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                    table.setItem(i, 5, targetCell);
                    for (int col = 0; col < values.size(); ++col)
                    {
                        auto* cell = new QTableWidgetItem(values.at(col));
                        if (used || c.requires_selection || col > 1)
                        {
                            cell->setFlags(used ? Qt::NoItemFlags : Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                        }
                        if (col >= 2)
                        {
                            cell->setToolTip(values.at(col).toHtmlEscaped());
                        }
                        table.setItem(i, col, cell);
                    }
                }
                scanSummary = QString(Ui("跳过 %1 项，其中 %2 项无可用程序。",
                                         "Skipped %1, including %2 without a usable program.",
                                         "%1 件をスキップ（有効なプログラムなし %2 件）。"))
                                  .arg(found.skipped.size())
                                  .arg(found.skip_reasons.size());
                QStringList skipped;
                for (const auto& entry : found.skip_reasons)
                {
                    if (skipped.size() == 12)
                    {
                        skipped << "…";
                        break;
                    }
                    skipped << QString::fromStdString(entry.first).toHtmlEscaped();
                }
                status.setToolTip(skipped.join("\n"));
                if (!found.steam_libraries.empty())
                {
                    QStringList roots;
                    for (const auto& name : found.steam_libraries)
                    {
                        roots << QString::fromStdString(name);
                    }
                    scanSummary += Ui("\n清单中的库 · ", "\nManifest libraries · ", "\nライブラリ · ") +
                                   roots.join("   ");
                }
                scanSummary += QString("   ·   %1 s").arg(elapsed.elapsed() / 1000.0, 0, 'f', 1);
                showSummary();
                filterRows();
                if (online)
                {
                    matchRows(matchableRows());
                }
            });
    };
    connect(&scan, &QPushButton::clicked, &dialog,
            [&]
            {
                startScan(false);
            });
    connect(&quick, &QPushButton::clicked, &dialog,
            [&]
            {
                startScan(true);
            });
    connect(&apply, &QPushButton::clicked, &dialog,
            [&]
            {
                auto rows = visibleRows();
                if (rows.empty())
                {
                    // 先固定按钮显示的范围，取消筛选后再展示每行的导入结果。
                    rows = reviewedRows;
                    exceptions.setChecked(false);
                }
                int added = 0, linked = 0, failed = 0, pending = 0;
                ImportCovers covers(library_, ImportSources(),
                                    [this]
                                    {
                                        metadataChanged_ = true;
                                    });
                const auto enabled = [&](int row)
                {
                    return table.item(row, 0)->flags().testFlag(Qt::ItemIsEnabled);
                };
                for (const auto& index : rows)
                {
                    const auto row = index.row();
                    const auto& c = candidates.at(row);
                    if (c.Registered() || !enabled(row))
                    {
                        continue;
                    }
                    if (c.executable.empty())
                    {
                        ++pending;
                        setResult(row, Ui("请选择启动程序", "Choose program", "起動プログラムを選択"));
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
                    if (destination->currentIndex() < 0)
                    {
                        ++pending;
                        setResult(row, Ui("请先选择登记目标", "Choose a destination", "登録先を選択"));
                        continue;
                    }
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
                    auto edition = table.item(row, 1)->text().trimmed();
                    if (!create && !c.steam_app_id.empty())
                    {
                        const auto game =
                            library_.Show(destination->currentData().toString().toStdString(),
                                          destination->currentData(Qt::UserRole + 1).toLongLong());
                        if (const auto* error = std::get_if<Error>(&game))
                        {
                            ++failed;
                            setResult(row, ErrorText(*error));
                            continue;
                        }
                        edition = ChooseEdition(&dialog, std::get<Game>(game),
                                                QString::fromStdString(c.steam_app_id), edition);
                        if (edition.isEmpty())
                        {
                            ++pending;
                            setResult(row, Ui("未选择版本", "No edition selected", "バージョン未選択"));
                            continue;
                        }
                    }
                    const auto program = FromUtf8(c.executable);
                    const Subjects none;
                    const auto& subjects = review ? review->confirmed : none;
                    const auto result =
                        create ? library_.Add(title.toStdString(), edition.toStdString(), program,
                                              c.steam_app_id, subjects)
                               : library_.Install(destination->currentData().toString().toStdString(),
                                                  edition.toStdString(), program,
                                                  destination->currentData(Qt::UserRole + 1).toLongLong(),
                                                  c.steam_app_id, subjects);
                    if (const auto* error = std::get_if<Error>(&result))
                    {
                        setResult(row, ErrorText(*error));
                        ++failed;
                        continue;
                    }
                    const auto& game = std::get<Game>(result);
                    selected = game.id;
                    if (create)
                    {
                        ++added;
                        target.addItem(TargetLabel(game), QString::fromStdString(game.id));
                    }
                    else
                    {
                        ++linked;
                        target.setItemText(destination->currentIndex(), TargetLabel(game));
                    }
                    target.setItemData(create ? target.count() - 1 : destination->currentIndex(),
                                       static_cast<qlonglong>(game.revision), Qt::UserRole + 1);
                    QString resultText =
                        create ? Ui("已新建", "Added", "追加済み") : Ui("已关联", "Linked", "登録済み");
                    if (!c.steam_app_id.empty() && game.play_seconds)
                    {
                        resultText += QString(Ui(" · 累计 %1", " · Total %1", " · 累計 %1"))
                                          .arg(history::Duration(game.play_seconds));
                    }
                    setResult(row, resultText);
                    if (create && review && !review->cover.isNull() &&
                        !SaveCover(directory_, QString::fromStdString(game.id), review->cover))
                    {
                        setResult(row, Ui("已新建 · 展示封面保存失败", "Added · cover not saved",
                                          "追加済み・表紙未保存"));
                    }
                    else if (create && review && review->cover.isNull() &&
                             std::ranges::any_of(subjects,
                                                 [](const Subject& item)
                                                 {
                                                     return item.fields.contains("cover");
                                                 }))
                    {
                        covers.games.emplaceBack(game.id, game.revision);
                    }
                    reviews.erase(row);
                    offline.remove(row);
                    destination->setEnabled(false);
                    if (auto* choices = table.cellWidget(row, 3))
                    {
                        choices->setEnabled(false);
                    }
                    for (int col = 0; col < table.columnCount(); ++col)
                    {
                        table.item(row, col)->setFlags(Qt::NoItemFlags);
                    }
                }
                covers.LoadNext(*this);
                table.clearSelection();
                filterRows();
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
    steam.setChecked(steamMode);
    dialog.EnablePathDrops();
    dialog.exec();
    if (!selected.empty())
    {
        collection_.clear();
        developer_.clear();
        ClearFilters();
        Refresh(selected);
    }
}
