#include "application/discovery.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "batch_metadata.hpp"
#include "components/confirmation.hpp"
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
        const auto label = item.game_folder.empty() ? QFileInfo(full).fileName()
                                                    : QDir(PathText(item.game_folder)).relativeFilePath(full);
        choices->addItem(item.steam_app_id.empty() ? label : QDir::toNativeSeparators(full), full);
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
    if (event->possibleActions().testFlag(Qt::CopyAction) && !DroppedGames(*event->mimeData()).isEmpty())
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
    AddGames(DroppedGames(*event->mimeData()));
}

void LibraryWindow::AddGames(const QStringList& paths)
{
    if (paths.size() == 1)
    {
        AddGame(paths.first());
    }
    else if (!paths.empty())
    {
        ImportPaths(paths, settings_.value("import/source", defaultMetadataSource).toString());
    }
}

void LibraryWindow::Scan(const QString& root, bool steamMode)
{
    ImportPaths(QStringList() << root,
                settings_.value("scan/source", settings_.value("import/source")).toString(), steamMode);
}

void LibraryWindow::ImportPaths(const QStringList& paths, const QString& source, bool steamMode)
{
    const bool multiple = paths.size() > 1;
    QStringList inputs = multiple ? paths : QStringList();
    auto games = library_.List();
    if (const auto* error = std::get_if<Error>(&games))
    {
        Report(*error);
        return;
    }
    PathDialog dialog(this);
    dialog.setProperty("libraryReport", true);
    dialog.setWindowTitle(multiple ? Ui("批量添加作品", "Add games", "作品を一括追加")
                                   : Ui("扫描与导入", "Scan and import", "スキャンと登録"));
    dialog.resize(1120, 660);
    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    layout->setSpacing(14);
    auto* location = new QHBoxLayout;
    auto& path = dialog.path;
    path.setText(multiple ? QString() : paths.value(0));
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
    if (multiple)
    {
        provider.addItem(Ui("离线添加", "Offline", "オフライン"), "offline");
    }
    // 多选沿用添加作品的偏好。不支持批量请求的来源不能静默切换到另一站点。
    SelectMetadataSource(provider, multiple && provider.findData(source) < 0 ? "offline" : source);
    auto preferredSource = provider.currentData().toString();
    bool automaticSource = true;
    location->addWidget(&path, 1);
    location->addWidget(&folder);
    location->addWidget(&file);
    location->addWidget(&scan);
    if (multiple)
    {
        path.hide();
        folder.hide();
        file.hide();
        scan.setText(Ui("重新识别", "Rescan", "再検出"));
        scan.hide();
        quick.setText(Ui("重新识别并匹配", "Rescan and match", "再検出と照合"));
        auto* heading =
            desktop::Label(QString(Ui("添加 %1 个项目", "Add %1 items", "%1 件を追加")).arg(paths.size()),
                           desktop::TextRole::Heading);
        location->insertWidget(0, heading, 1);
    }
    location->addSpacing(12);
    location->addWidget(desktop::Label(Ui("资料来源", "Source", "情報源"), desktop::TextRole::Body));
    location->addWidget(&provider);
    location->addWidget(&quick);
    scan.setObjectName("scanLibrary");
    layout->addLayout(location);
    QPushButton advanced(Ui("高级选项", "Advanced", "詳細設定"));
    advanced.setCheckable(true);
    advanced.setObjectName("scanAdvanced");
    location->addWidget(&advanced);
    QWidget extra;
    auto* more = new QVBoxLayout(&extra);
    more->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(&extra);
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
                    if (!multiple || preferredSource != "mixed")
                    {
                        settings_.setValue(multiple ? "import/source" : "scan/source", preferredSource);
                    }
                }
            });
    QLineEdit ignore;
    ignore.setPlaceholderText(Ui("忽略文件名或目录名，用分号分隔",
                                 "Ignore file or folder names separated by semicolons",
                                 "除外するファイル名やフォルダー名をセミコロンで区切る"));
    auto* depthLabel = desktop::Label(Ui("子目录深度", "Depth", "深さ"), desktop::TextRole::Body);
    options->addWidget(depthLabel);
    options->addWidget(&depth);
    options->addSpacing(12);
    options->addWidget(&ignore, 1);
    options->addWidget(&includeTools);
    options->addWidget(&steam);
    options->addWidget(&otherLibraries);
    more->addLayout(options);
    if (multiple)
    {
        depthLabel->hide();
        depth.hide();
        ignore.hide();
        steam.hide();
    }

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
    more->addLayout(monitors);
    if (multiple)
    {
        saved.hide();
        watch.hide();
        unwatch.hide();
    }
#endif

    QComboBox target;
    std::vector<BatchItem> reviews;
    BatchReview review(&dialog, library_, reviews, false, ImportSources(PreferredLanguage(settings_)), 4);
    auto& table = review.Table();
    table.setColumnCount(6);
    table.setSelectionMode(QAbstractItemView::ExtendedSelection);
    const auto editTriggers = QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed;
    table.setEditTriggers(editTriggers);
    table.setObjectName("scanResults");
    table.setHorizontalHeaderLabels(
        QStringList() << Ui("作品标题", "Title", "タイトル") << Ui("版本", "Edition", "バージョン")
                      << Ui("识别结果", "Detection", "判定")
                      << Ui("启动程序", "Game executable", "起動プログラム") << Ui("状态", "Status", "状態")
                      << Ui("登记到", "Link to", "登録先"));
    table.horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    table.verticalHeader()->hide();
    table.verticalHeader()->setDefaultSectionSize(38);
    table.setWordWrap(false);
    table.setTextElideMode(Qt::ElideMiddle);
    desktop::SetupTable(table);
    table.horizontalHeader()->setMinimumSectionSize(95);
    table.setColumnWidth(0, 222);
    table.setColumnWidth(1, 105);
    table.setColumnWidth(2, 170);
    table.setColumnWidth(4, 175);
    table.setColumnWidth(5, 170);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    layout->addWidget(&review, 1);
    const auto showAdvanced = [&](bool open)
    {
        extra.setVisible(open);
        if (multiple)
        {
            scan.setVisible(open);
            quick.setVisible(open && provider.currentData() != "offline");
        }
        for (const int column : {1, 2, 5})
        {
            table.setColumnHidden(column, !open);
        }
    };
    connect(&advanced, &QPushButton::toggled, &dialog, showAdvanced);
    showAdvanced(false);
    advanced.setChecked(steamMode);
    QLabel status(Ui("每个目录列为一部作品。请核对预选的启动程序，或从列表中选择。",
                     "Each folder is one game. Review the suggested program or choose one from the list.",
                     "1フォルダーにつき1作品を表示します。起動プログラムを確認または選択してください。"));
    desktop::SetupMessage(status);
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
                                   preferredSource != "offline" &&
                                   std::ranges::all_of(candidates, &Candidate::SuggestsSteam);
            SelectMetadataSource(provider, steam.isChecked() || steamOnly ? "steam" : preferredSource);
        }
    };
    using Mode = BatchItem::Mode;
    bool matching = false;
    std::string selected;
    const auto editable = [&](int row)
    {
        return table.item(row, 0)->flags().testFlag(Qt::ItemIsEnabled);
    };
    const auto canAdd = [&](int row)
    {
        const auto* destination = qobject_cast<QComboBox*>(table.cellWidget(row, 5));
        return editable(row) && destination && destination->currentIndex() >= 0 &&
               !candidates.at(row).executable.empty() && !table.item(row, 0)->text().trimmed().isEmpty() &&
               (reviews[row].mode != Mode::Match || review.Ready(row));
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
    // 已有匹配的作品保留当前候选，避免复查其他作品时改动选择。
    const auto matchable = [&](int row)
    {
        const auto& c = candidates.at(row);
        const auto* title = table.item(row, 0);
        return title && title->flags().testFlag(Qt::ItemIsEnabled) && !table.isRowHidden(row) &&
               !c.Registered() && !c.executable.empty() && !c.auxiliary &&
               reviews[row].mode != Mode::LocalOnly && !review.Ready(row);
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
    QModelIndexList checked;
    bool hasPending = false;
    const auto updateAction = [&]
    {
        const auto rows = visibleRows();
        const bool enabled = !matching && table.isEnabled();
        const bool ready = enabled && !rows.empty() &&
                           std::ranges::all_of(rows,
                                               [&](const QModelIndex& index)
                                               {
                                                   return editable(index.row()) &&
                                                          !candidates.at(index.row()).executable.empty();
                                               });
        apply.setText(
            QString(Ui("添加勾选项 (%1)", "Add checked (%1)", "チェック分を追加 (%1)")).arg(checked.size()));
        apply.setEnabled(enabled && !checked.empty());
        change.setEnabled(enabled && rows.size() == 1 && editable(rows.first().row()));
        match.setText(rows.empty() ? Ui("匹配待处理项", "Match pending", "未照合分を検索")
                                   : Ui("匹配所选", "Match selected", "選択分を照合"));
        const bool online = provider.currentData() != "offline";
        match.setVisible(online);
        quick.setVisible(online && (!multiple || advanced.isChecked()));
        match.setEnabled(online && (rows.empty() ? enabled && hasPending : ready));
        local.setVisible(online);
        local.setEnabled(ready);
    };
    connect(&provider, &QComboBox::currentIndexChanged, &dialog, updateAction);
    const auto filterRows = [&]
    {
        checked.clear();
        hasPending = false;
        for (int row = 0; row < table.rowCount(); ++row)
        {
            auto* title = table.item(row, 0);
            const bool ready = canAdd(row) && title->checkState() == Qt::Checked;
            if (ready)
            {
                checked.append(table.model()->index(row, 0));
            }
            table.setRowHidden(row, exceptions.isChecked() && (ready || !editable(row)));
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
    connect(&table, &QTableWidget::itemSelectionChanged, &dialog, updateAction);
    const auto setResult = [&](int row, const QString& text)
    {
        auto* cell = table.item(row, 4);
        cell->setText(text);
        cell->setToolTip(text.toHtmlEscaped());
    };
    const auto describe = [&](int row)
    {
        reviews[row].context = QDir::toNativeSeparators(table.item(row, 3)->text()) + "\n" +
                               table.item(row, 1)->text() + " · " + table.item(row, 2)->text();
    };
    const auto localOnly = [&](int row, bool select, Mode mode = Mode::ScanOnly)
    {
        const QSignalBlocker block(&table);
        auto* title = table.item(row, 0);
        if (review.Ready(row))
        {
            // 取消资料关联时恢复检索前的本地标题，保留用户主动输入的名字。
            title->setText(QString::fromStdString(reviews[row].title));
            title->setData(Qt::UserRole, title->text());
        }
        review.ClearMatch(row);
        describe(row);
        reviews[row].mode = mode;
        title->setFlags(title->flags() | Qt::ItemIsUserCheckable);
        title->setCheckState(select ? Qt::Checked : Qt::Unchecked);
        setResult(row, Ui("仅本地添加", "Local only", "ローカルのみ"));
    };
    // 勾选决定写入范围，行选择仅用于预览和调整，不得让切换预览改变待添加的数量。
    connect(&table, &QTableWidget::cellChanged, &dialog,
            [&](int row, int column)
            {
                if (matching || column > 1 || !table.item(row, 4) || !editable(row))
                {
                    return;
                }
                auto* cell = table.item(row, column);
                if (cell->data(Qt::UserRole).toString() != cell->text())
                {
                    const QSignalBlocker block(&table);
                    cell->setData(Qt::UserRole, cell->text());
                    if (reviews[row].mode == Mode::Match)
                    {
                        review.ClearMatch(row);
                        auto* title = table.item(row, 0);
                        title->setCheckState(Qt::Unchecked);
                        title->setFlags(title->flags() & ~Qt::ItemIsUserCheckable);
                        setResult(row, Ui("请重新匹配或仅本地添加", "Match again or add locally",
                                          "再照合またはローカル"));
                    }
                    describe(row);
                    review.Preview();
                }
                filterRows();
            });
    connect(&local, &QPushButton::clicked, &dialog,
            [&]
            {
                for (const auto& index : visibleRows())
                {
                    localOnly(index.row(), true, Mode::LocalOnly);
                }
                review.Preview();
                filterRows();
            });
    connect(&provider, &QComboBox::activated, &dialog,
            [&]
            {
                if (provider.currentData() == "offline")
                {
                    // 切换到离线后不再保留可提交的联网资料或后续封面请求。
                    for (int row = 0; row < table.rowCount(); ++row)
                    {
                        if (editable(row) && !candidates[row].executable.empty() &&
                            reviews[row].mode == Mode::Match)
                        {
                            localOnly(row, table.item(row, 0)->checkState() == Qt::Checked);
                        }
                    }
                    review.Preview();
                    filterRows();
                    status.setText(Ui("已切换到离线添加，请勾选要添加的作品。",
                                      "Offline. Check the games to add.",
                                      "オフラインで追加する作品を選択してください。"));
                }
            });
    std::filesystem::path scanRoot;
    review.prepare = [&](int row)
    {
        const auto& candidate = candidates.at(row);
        auto& item = reviews[row];
        const auto localTitle =
            review.Ready(row) ? item.title : table.item(row, 0)->text().trimmed().toStdString();
        item = BatchItem();
        item.allowPreselect = candidate.matching_games.empty() && candidate.steam_games.empty() &&
                              qobject_cast<QComboBox*>(table.cellWidget(row, 5))->currentIndex() == 0;
        item.title = localTitle;
        item.edition = table.item(row, 1)->text().trimmed().toStdString();
        // 混合目录按行切换，不能让普通作品也发往 Steam，或覆盖用户指定的站点。
        item.preferSteam = automaticSource && provider.currentData() != "mixed" &&
                           provider.currentData() != "steam" && candidate.SuggestsSteam();
        if (!candidate.auxiliary && item.title == candidate.title)
        {
            item.program = FromUtf8(candidate.executable);
            item.scanRoot = scanRoot;
            item.terms = ImportSearchTerms(candidate.suggested_titles).mid(0, maxSearchTitles);
            item.steam = !candidate.steam_app_id.empty();
        }
        describe(row);
    };
    const auto matchRows = [&](const QModelIndexList& rows)
    {
        if (rows.empty())
        {
            return;
        }
        const QFileInfo rootInfo(path.text().trimmed());
        scanRoot = inputs.isEmpty() && rootInfo.isDir() ? FilePath(rootInfo.canonicalFilePath())
                                                        : std::filesystem::path();
        QList<int> indices;
        for (const auto& index : rows)
        {
            indices.append(index.row());
        }
        table.setCurrentCell(indices.first(), 0, QItemSelectionModel::NoUpdate);
        review.Match(indices, provider.currentData().toString());
    };
    connect(&match, &QPushButton::clicked, &dialog,
            [&]
            {
                const auto rows = visibleRows();
                matchRows(rows.empty() ? matchableRows() : rows);
            });
    QString scanSummary;
    QString completion;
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
    bool onlineScan = false;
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
        auto& candidate = candidates.at(row);
        const bool fromFolder =
            !candidate.game_folder.empty() &&
            std::ranges::find(candidate.programs, program.toStdString()) != candidate.programs.end();
        auto result = fromFolder ? DiscoverGame(library_, candidate.game_folder, request.root, true)
                                 : Discover(library_, request);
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
        const auto title = review.Ready(row) ? QString::fromStdString(reviews[row].title)
                                             : table.item(row, 0)->text().trimmed();
        const bool edited = !title.isEmpty() && title.toStdString() != candidate.title;
        auto& next = found.front();
        const bool listed =
            std::ranges::find(candidate.programs, next.executable) != candidate.programs.end();
        if (listed)
        {
            // 单文件识别不知道原来的扫描目录，换同组程序时沿用作品标题和关联建议。
            if (fromFolder)
            {
                next.game_folder = candidate.game_folder;
            }
            else if (!candidate.auxiliary || !candidate.steam_app_id.empty())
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
        const bool keepLocal = reviews[row].mode == Mode::LocalOnly;
        QSignalBlocker block(&table);
        review.ClearMatch(row);
        table.item(row, 0)->setText(edited && listed ? title : QString::fromStdString(candidate.title));
        table.item(row, 1)->setText(QString::fromStdString(candidate.edition));
        table.item(row, 2)->setText(Detection(candidate));
        table.item(row, 2)->setToolTip(table.item(row, 2)->text().toHtmlEscaped());
        for (int col = 0; col < 2; ++col)
        {
            auto* cell = table.item(row, col);
            cell->setFlags(cell->flags() | Qt::ItemIsEditable);
            cell->setData(Qt::UserRole, cell->text());
        }
        const bool search =
            onlineScan && !keepLocal && provider.currentData() != "offline" && !candidate.auxiliary;
        localOnly(row,
                  !search && !candidate.auxiliary && candidate.matching_games.empty() &&
                      candidate.steam_games.empty() && !candidate.title.empty(),
                  keepLocal ? Mode::LocalOnly : Mode::ScanOnly);
        block.unblock();
        table.setCurrentCell(row, 0, QItemSelectionModel::NoUpdate);
        review.Preview();
        filterRows();
        showSummary();
        if (search)
        {
            matchRows(QModelIndexList() << table.model()->index(row, 0));
        }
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
        const QSignalBlocker block(&table);
        hasPending = false;
        checked.clear();
        review.Reset(0);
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
    const auto browse = [&](const QStringList& files)
    {
        if (files.isEmpty() || files.first().isEmpty())
        {
            return;
        }
        const bool grouped = files.size() > 1;
        inputs = grouped ? files : QStringList();
        if (grouped)
        {
            steam.setChecked(false);
        }
        // 多选是独立的作品路径，不能被当成一个递归扫描或持续监听的目录。
        steam.setDisabled(grouped);
        depth.setDisabled(grouped);
        ignore.setDisabled(grouped);
#ifdef Q_OS_WIN
        watch.setDisabled(grouped || otherLibraries.isChecked());
#endif
        path.setReadOnly(grouped);
        path.setToolTip(grouped ? files.join("\n").toHtmlEscaped() : QString());
        const QSignalBlocker block(&path);
        path.setText(
            grouped ? QString(Ui("已选择 %1 个项目", "%1 items selected", "%1 件を選択")).arg(files.size())
                    : QDir::toNativeSeparators(files.first()));
        invalidate();
    };
    connect(&folder, &QPushButton::clicked, &dialog,
            [&]
            {
                browse(QStringList() << QFileDialog::getExistingDirectory(
                           &dialog, Ui("选择要扫描的目录", "Choose folder to scan", "対象フォルダーを選択")));
            });
    connect(&file, &QPushButton::clicked, &dialog,
            [&]
            {
                browse(QFileDialog::getOpenFileNames(
                    &dialog, Ui("选择游戏程序", "Choose game programs", "ゲームプログラムの選択"), QString(),
                    ScanFilter(), nullptr, QFileDialog::DontResolveSymlinks));
            });
    const auto setControls = [&](bool enabled)
    {
        for (auto* control : dialog.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        {
            if (control != &done && control != &status && control != &apply && control != &scanning &&
                !(matching && control == &review))
            {
                control->setEnabled(enabled);
            }
        }
#ifdef Q_OS_WIN
        watch.setEnabled(enabled && inputs.isEmpty() && !otherLibraries.isChecked());
        unwatch.setEnabled(enabled && saved.currentIndex() >= 0);
#endif
        updateAction();
    };
    review.busyChanged = [&](bool busy)
    {
        if (matching == busy)
        {
            return;
        }
        matching = busy;
        setControls(!busy);
        table.setEditTriggers(busy ? QAbstractItemView::NoEditTriggers : editTriggers);
        const QSignalBlocker block(&table);
        for (int row = 0; row < table.rowCount(); ++row)
        {
            if (!editable(row))
            {
                continue;
            }
            for (int col : {3, 5})
            {
                if (auto* control = table.cellWidget(row, col))
                {
                    control->setEnabled(!busy);
                }
            }
            auto* title = table.item(row, 0);
            title->setData(Qt::UserRole, title->text());
        }
        status.setText(
            busy ? Ui("正在匹配资料，可随时停止。", "Matching games. Stop at any time.",
                      "照合中。いつでも停止できます。")
                 : Ui("勾选要添加的作品。未匹配的作品可重试或仅本地添加。",
                      "Check games to add. Retry unmatched games or add locally.",
                      "追加する作品をチェックしてください。未照合分は再試行またはローカルで追加できます。"));
        filterRows();
    };
    const auto readOptions = [&]
    {
        ScanOptions request;
        if (inputs.isEmpty())
        {
            request.root = FilePath(path.text().trimmed());
        }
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
                browse(QStringList() << PathText(item.root));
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
    if (!multiple)
    {
        reload();
    }
#endif
    connect(&done, &QPushButton::clicked, &dialog, &QDialog::accept);
    const auto startScan = [&](bool online)
    {
        exceptions.setChecked(false);
        onlineScan = online;
        auto request = readOptions();
        request.include_tools = includeTools.isChecked();
        hasPending = false;
        checked.clear();
        elapsed.start();
        clock.start(150);
        scanning.show();
        review.Reset(0);
        status.setToolTip({});
        setControls(false);
        status.setText(Ui("正在读取目录…", "Reading folder…", "読み込み中…"));
        RunAsync(
            dialog,
            [library = library_, request, paths = inputs]
            {
                if (!paths.isEmpty())
                {
                    std::vector<std::filesystem::path> roots;
                    for (const auto& path : paths)
                    {
                        roots.push_back(FilePath(path));
                    }
                    return DiscoverGames(library, roots, request.include_tools);
                }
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
                QSignalBlocker block(&table);
                review.Reset(static_cast<int>(candidates.size()));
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
                    connect(destination, &QComboBox::activated, &dialog,
                            [&, i]
                            {
                                // 变更登记目标后不能沿用新建作品时的默认勾选。
                                table.item(i, 0)->setCheckState(Qt::Unchecked);
                                filterRows();
                            });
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
                            : used ? Ui("已登记", "Registered", "登録済み")
                            : c.requires_selection
                                ? Ui("请选择启动程序", "Choose program", "起動プログラムを選択")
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
                        if (col < 2)
                        {
                            cell->setData(Qt::UserRole, cell->text());
                        }
                        if (col >= 2)
                        {
                            cell->setToolTip(values.at(col).toHtmlEscaped());
                        }
                        table.setItem(i, col, cell);
                    }
                    if (!used && !c.requires_selection && (!online || c.auxiliary))
                    {
                        const bool safe = !c.auxiliary && c.matching_games.empty() && c.steam_games.empty() &&
                                          !c.title.empty() && suggested == 0;
                        localOnly(i, safe);
                        if (!safe)
                        {
                            setResult(i, values.at(4));
                        }
                    }
                    else
                    {
                        describe(i);
                    }
                }
                scanSummary = QString(Ui("跳过 %1 项，其中 %2 项无可用程序。",
                                         "Skipped %1, including %2 without a usable program.",
                                         "%1 件をスキップ（有効なプログラムなし %2 件）。"))
                                  .arg(found.skipped.size())
                                  .arg(found.skip_reasons.size());
                QStringList skipped;
                for (const auto& entry : found.skipped)
                {
                    if (skipped.size() == 12)
                    {
                        skipped << "…";
                        break;
                    }
                    skipped << QString::fromStdString(entry).toHtmlEscaped();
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
                block.unblock();
                showSummary();
                filterRows();
                if (table.rowCount() > 0)
                {
                    table.setCurrentCell(0, 0, QItemSelectionModel::NoUpdate);
                }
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
                // 逐项写入期间会刷新行状态，先固定按钮显示的勾选范围。
                const auto rows = checked;
                exceptions.setChecked(false);
                const QSignalBlocker block(&table);
                int added = 0, linked = 0, failed = 0, pending = 0;
                bool coverFailed = false;
                ImportCovers covers(library_, ImportSources(),
                                    [this]
                                    {
                                        metadataChanged_ = true;
                                    });
                for (const auto& index : rows)
                {
                    const auto row = index.row();
                    const auto& c = candidates.at(row);
                    if (c.Registered() || !canAdd(row))
                    {
                        continue;
                    }
                    const auto& item = reviews.at(row);
                    auto* destination = qobject_cast<QComboBox*>(table.cellWidget(row, 5));
                    const bool create = destination->currentIndex() == 0;
                    const auto title = table.item(row, 0)->text().trimmed();
                    if (create && target.findText(title + "  ·  ", Qt::MatchStartsWith) > 0 &&
                        !desktop::Confirm(
                            &dialog, brandName,
                            QString(Ui("已有同名作品“%1”。仍要另建作品吗？", "Create another game named %1?",
                                       "同名の作品 %1 を新規登録しますか？"))
                                .arg(title),
                            desktop::ButtonRole::Primary, QMessageBox::No))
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
                    const auto& subjects = review.SubjectsFor(row);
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
                    if (create && !item.cover.isNull() &&
                        !SaveCover(directory_, QString::fromStdString(game.id), item.cover))
                    {
                        coverFailed = true;
                        setResult(row, Ui("已新建 · 展示封面保存失败", "Added · cover not saved",
                                          "追加済み・表紙未保存"));
                    }
                    else if (create && item.cover.isNull() &&
                             std::ranges::any_of(subjects,
                                                 [](const Subject& item)
                                                 {
                                                     return item.fields.contains("cover");
                                                 }))
                    {
                        covers.games.emplaceBack(game.id, game.revision);
                    }
                    review.ClearMatch(row);
                    table.item(row, 0)->setCheckState(Qt::Unchecked);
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
                review.Preview();
                table.clearSelection();
                filterRows();
                if (!coverFailed && added + linked == table.rowCount() &&
                    (inputs.isEmpty() || inputs.size() == table.rowCount()))
                {
                    completion = QString(Ui("已添加 %1 部作品", "Added %1 games", "%1 作品を追加しました"))
                                     .arg(added + linked);
                    dialog.accept();
                    return;
                }
                status.setText(QString(Ui("新增 %1 · 关联 %2 · 跳过 %3 · 待确认 %4 · 失败 %5",
                                          "Added %1 · linked %2 · skipped %3 · pending %4 · failed %5",
                                          "追加 %1・登録 %2・除外 %3・要確認 %4・失敗 %5"))
                                   .arg(added)
                                   .arg(linked)
                                   .arg(table.rowCount() - added - linked - pending - failed)
                                   .arg(pending)
                                   .arg(failed));
            });
    // 回车不应在核对期间意外清空整批结果。
    for (auto* button : dialog.findChildren<QPushButton*>())
    {
        button->setAutoDefault(false);
    }
    updateAction();
    steam.setChecked(steamMode);
    if (multiple)
    {
        startScan(preferredSource != "offline");
    }
    else
    {
        dialog.pathsDropped = browse;
        dialog.EnablePathDrops(
            [](const QFileInfo& file)
            {
                return file.isDir() || CanScanProgram(file);
            });
    }
    dialog.exec();
    if (!selected.empty())
    {
        collection_.clear();
        developer_.clear();
        ClearFilters();
        Refresh(selected);
        if (!completion.isEmpty())
        {
            Notify(*this, completion);
        }
    }
}
