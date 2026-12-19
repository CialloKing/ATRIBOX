#include "artwork.hpp"
#include "async.hpp"
#include "library_window.hpp"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTemporaryFile>
#include <QVBoxLayout>

using namespace atri;

namespace
{
QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

const QStringList labels = QStringList() << "中文名" << "原名" << "英文名" << "别名" << "简介" << "厂商"
                                         << "发售日" << "发行版本" << "封面" << "背景图" << "标签" << "角色"
                                         << "声优" << "相关作品" << "评分";
} // namespace

void LibraryWindow::EditMetadata()
{
    if (!Current())
    {
        return;
    }
    const auto id = Current()->id;
    auto initial = library_.GetMetadata(id);
    if (const auto* error = std::get_if<Error>(&initial))
    {
        Report(*error);
        return;
    }
    auto info = std::get<Metadata>(std::move(initial));
    QDialog dialog(this);
    dialog.setStyleSheet("QDialog { background: #f5f8fc; } "
                         "QPlainTextEdit, QListWidget { border: 1px solid #dce5f0; border-radius: 7px; "
                         "background: white; padding: 5px; } "
                         "QListWidget::item { padding: 6px; } "
                         "QListWidget::item:selected { background: #e1f0ff; color: #1666bf; }");
    dialog.setWindowTitle("资料与来源 · " + Text(Current()->title));
    dialog.resize(828, 536);
    auto* layout = new QHBoxLayout(&dialog);
    layout->setContentsMargins(22, 22, 22, 22);
    layout->setSpacing(22);
    auto* local = new QVBoxLayout;
    auto* remote = new QVBoxLayout;
    layout->addLayout(local, 4);
    layout->addLayout(remote, 5);
    local->addWidget(new QLabel("本地资料"));
    QComboBox field;
    for (const auto& name : MetadataFields())
    {
        field.addItem(labels.at(field.count()), Text(name));
    }
    field.setCurrentIndex(field.findData("description"));
    local->addWidget(&field);
    QLabel origin;
    local->addWidget(&origin);
    QPlainTextEdit editor;
    editor.setPlaceholderText("填写内容并锁定后，刷新将保留你的修改。");
    local->addWidget(&editor, 2);
    auto* actions = new QHBoxLayout;
    QPushButton save("保存并锁定"), unlock("解除锁定");
    actions->addWidget(&save);
    actions->addWidget(&unlock);
    local->addLayout(actions);
    QPlainTextEdit alternatives;
    alternatives.setReadOnly(true);
    alternatives.setPlaceholderText("关联后可在这里比较各站资料。");
    local->addWidget(new QLabel("各来源的内容"));
    local->addWidget(&alternatives, 1);
    QPushButton cover("下载并替换展示封面");
    local->addWidget(&cover);

    auto* top = new QHBoxLayout;
    QComboBox source;
    source.addItem("Bangumi", "bangumi");
    source.addItem("VNDB", "vndb");
    source.addItem("Steam", "steam");
    QLineEdit query(Text(Current()->title));
    QPushButton search("联网搜索");
    search.setDefault(true);
    top->addWidget(&source);
    top->addWidget(&query, 1);
    top->addWidget(&search);
    remote->addLayout(top);
    QListWidget matches;
    remote->addWidget(&matches, 1);
    auto* row = new QHBoxLayout;
    QLineEdit external;
    external.setPlaceholderText("外部 ID，例如 15912");
    QPushButton fetch("预览条目");
    row->addWidget(&external, 1);
    row->addWidget(&fetch);
    remote->addLayout(row);
    QPlainTextEdit preview;
    preview.setPlaceholderText("请选择候选或输入外部 ID，再预览。只会向所选站点发送搜索词或 ID。");
    preview.setReadOnly(true);
    remote->addWidget(&preview, 2);
    QPushButton bind("确认关联并更新资料");
    bind.setObjectName("primary");
    bind.setEnabled(false);
    remote->addWidget(&bind);
    std::optional<Subject> candidate;
    const auto showField = [&]
    {
        const auto key = field.currentData().toString().toStdString();
        const auto current = info.fields.contains(key) ? info.fields.at(key) : MetadataValue();
        editor.setPlainText(Text(current.value));
        origin.setText(current.locked           ? "手工锁定"
                       : current.source.empty() ? "未填写"
                                                : "当前来源 · " + Text(current.source));
        unlock.setEnabled(current.locked);
        alternatives.clear();
        if (info.alternatives.contains(key))
        {
            for (const auto& [from, value] : info.alternatives.at(key))
            {
                alternatives.appendPlainText((from == "manual" ? "手工" : Text(from)) + "\n" + Text(value) +
                                             "\n");
            }
        }
        cover.setVisible(key == "cover" && !current.value.empty());
    };
    const auto reset = [&]
    {
        matches.clear();
        preview.clear();
        candidate.reset();
        bind.setEnabled(false);
        const auto key = source.currentData().toString().toStdString();
        external.setText(info.external_ids.contains(key) ? Text(info.external_ids.at(key)) : QString());
    };
    const auto apply = [&](Result<Metadata> result)
    {
        if (const auto* error = std::get_if<Error>(&result))
        {
            Report(*error);
            return;
        }
        info = std::get<Metadata>(std::move(result));
        showField();
    };
    const auto busy = [&](bool wait)
    {
        for (auto* widget : dialog.findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        {
            widget->setEnabled(!wait);
        }
        bind.setEnabled(!wait && candidate.has_value());
        unlock.setEnabled(!wait && info.fields.contains(field.currentData().toString().toStdString()) &&
                          info.fields.at(field.currentData().toString().toStdString()).locked);
    };
    connect(&field, &QComboBox::currentIndexChanged, &dialog, showField);
    connect(&source, &QComboBox::currentIndexChanged, &dialog, reset);
    connect(&save, &QPushButton::clicked, &dialog,
            [&]
            {
                apply(library_.EditField(id, field.currentData().toString().toStdString(),
                                         editor.toPlainText().toStdString(), info.revision));
            });
    connect(&unlock, &QPushButton::clicked, &dialog,
            [&]
            {
                apply(library_.EditField(id, field.currentData().toString().toStdString(), std::nullopt,
                                         info.revision));
            });
    connect(&cover, &QPushButton::clicked, &dialog,
            [&]
            {
                busy(true);
                RunAsync(
                    dialog,
                    [url = info.fields.at("cover").value]
                    {
                        return FetchCover(url);
                    },
                    [&](const Result<std::string>& result)
                    {
                        busy(false);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            Report(*error);
                            return;
                        }
                        const auto current = library_.Show(id, info.revision);
                        if (const auto* changed = std::get_if<Error>(&current))
                        {
                            Report(*changed);
                            return;
                        }
                        QTemporaryFile file;
                        const auto& bytes = std::get<std::string>(result);
                        if (!file.open() ||
                            file.write(bytes.data(), bytes.size()) != static_cast<qint64>(bytes.size()) ||
                            !file.flush() || !SaveCover(directory_, Text(id), file.fileName()))
                        {
                            Report(Error(9, "COVER_FAILED", "封面未保存，请检查图片格式和档案目录"));
                            return;
                        }
                        dialog.accept();
                    });
            });
    connect(&search, &QPushButton::clicked, &dialog,
            [&]
            {
                reset();
                busy(true);
                preview.setPlainText("正在检索…");
                RunAsync(
                    dialog,
                    [site = source.currentData().toString().toStdString(), term = query.text().toStdString()]
                    {
                        return SearchSubjects(site, term);
                    },
                    [&](const Result<Subjects>& result)
                    {
                        busy(false);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            preview.setPlainText(Text(error->message));
                            return;
                        }
                        for (const auto& item : std::get<Subjects>(result))
                        {
                            auto f = item.fields;
                            auto* hit = new QListWidgetItem(Text(item.external_id + "  ·  " + f["original"] +
                                                                 "  " + f["name_cn"] + "\n" + f["developer"] +
                                                                 "   " + f["released"]),
                                                            &matches);
                            hit->setData(Qt::UserRole, Text(item.external_id));
                        }
                        preview.setPlainText(matches.count() ? "选择候选后点击「预览条目」。"
                                                             : "没有匹配的条目");
                    });
            });
    connect(&matches, &QListWidget::currentItemChanged, &dialog,
            [&](QListWidgetItem* item)
            {
                if (item)
                {
                    external.setText(item->data(Qt::UserRole).toString());
                }
            });
    connect(&external, &QLineEdit::textChanged, &dialog,
            [&]
            {
                candidate.reset();
                bind.setEnabled(false);
                preview.clear();
            });
    connect(&fetch, &QPushButton::clicked, &dialog,
            [&]
            {
                candidate.reset();
                busy(true);
                preview.setPlainText("正在读取…");
                RunAsync(
                    dialog,
                    [site = source.currentData().toString().toStdString(),
                     key = external.text().trimmed().toStdString()]
                    {
                        return FetchSubject(site, key);
                    },
                    [&](const Result<Subject>& result)
                    {
                        busy(false);
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            preview.setPlainText(Text(error->message));
                            return;
                        }
                        candidate = std::get<Subject>(result);
                        QStringList lines;
                        for (int i = 0; i < field.count(); ++i)
                        {
                            const auto name = field.itemData(i).toString().toStdString();
                            if (candidate->fields.contains(name))
                            {
                                lines << field.itemText(i) + "\n" + Text(candidate->fields.at(name));
                            }
                        }
                        preview.setPlainText(lines.join("\n\n"));
                        bind.setEnabled(true);
                    });
            });
    connect(&bind, &QPushButton::clicked, &dialog,
            [&]
            {
                if (candidate)
                {
                    apply(library_.ApplySubject(id, *candidate, info.revision, true));
                    reset();
                }
            });
    showField();
    reset();
    dialog.exec();
    Refresh(id);
}
