#include "link_review.hpp"
#include "application/recognition.hpp"
#include "artwork.hpp"
#include "async.hpp"
#include "subject.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

using namespace atri;
namespace
{
QString ReleaseInfo(const Subject& item)
{
    // clang-format off
    static const std::initializer_list<const char*> fields =
    {
        "developer", "released", "edition"
    };
    // clang-format on
    return SubjectSummary(item, fields);
}

QString EvidenceText(const MatchEvidence& match, bool namesakes)
{
    QStringList parts;
    if (match.reference == Evidence::Same)
    {
        parts << Ui("跨站 ID 一致", "Cross-site ID matches", "サイト間 ID 一致");
    }
    if (match.reference == Evidence::Different)
    {
        parts << Ui("⚠ 跨站 ID 冲突", "⚠ Conflicting ID", "⚠ ID 不一致");
    }
    if (match.reference == Evidence::Ambiguous)
    {
        parts << Ui("⚠ 对应多个 ID", "⚠ Multiple IDs", "⚠ 複数の ID");
    }
    if (match.title == Evidence::Same)
    {
        parts << Ui("标题或别名一致", "Title or alias matches", "タイトルまたは別名が一致");
    }
    if (match.title == Evidence::Different || match.differentOriginal || match.differentEdition)
    {
        parts << Ui("⚠ 标题或版本不同，请核对续作和发行版", "⚠ Check title, sequel and edition",
                    "⚠ タイトル・続編・版を確認");
    }
    if (namesakes || (match.title == Evidence::Same && match.reference != Evidence::Same &&
                      match.developer != Evidence::Same && match.release != Evidence::Same))
    {
        parts << Ui("⚠ 可能同名", "⚠ Possible namesake", "⚠ 同名の可能性");
    }
    if (match.developer != Evidence::Unknown)
    {
        parts << (match.developer == Evidence::Same
                      ? Ui("厂商一致", "Developer matches", "メーカー一致")
                      : Ui("⚠ 厂商不同", "⚠ Different developer", "⚠ メーカー不一致"));
    }
    if (match.release != Evidence::Unknown)
    {
        parts << (match.release == Evidence::Same
                      ? Ui("发售日一致", "Date matches", "発売日一致")
                      : Ui("⚠ 发售日不同", "⚠ Different release date", "⚠ 発売日不一致"));
    }
    return parts.join("  ·  ");
}

QLabel* Note(QBoxLayout* layout)
{
    auto* label = new QLabel;
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setObjectName("caption");
    layout->addWidget(label);
    return label;
}
} // namespace

LinkReview::LinkReview(QWidget* parent, const ImportSources& sources, const SourceOrder& order,
                       const Subject& selected, const QImage& image, const QString& title, bool manual)
    : QDialog(parent), sources_(sources), order_(order), selected_(selected), original_(image),
      originalTitle_(title)
{
    setWindowTitle(Ui("核对跨站关联", "Review links", "サイト間の連携を確認"));
    resize(960, 680);
    auto* page = new QVBoxLayout(this);
    Note(page)->setText(Ui(
        "仅关联勾选的条目。更换候选后需重新勾选，未完成和失败的来源会跳过。",
        "Only checked entries are linked. Check again after changing a result. Pending or failed sites are "
        "skipped.",
        "チェックした項目だけ連携します。変更後は再確認してください。取得中・失敗したサイトは除外します。"));
    progress_ = Note(page);
    auto* columns = new QHBoxLayout;
    page->addLayout(columns, 1);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    auto* list = new QWidget;
    sites_ = new QVBoxLayout(list);
    sites_->setAlignment(Qt::AlignTop);
    scroll->setWidget(list);
    columns->addWidget(scroll, 5);
    auto* right = new QVBoxLayout;
    columns->addLayout(right, 4);
    right->addWidget(
        new QLabel(Ui("合并预览 · 登记标题", "Preview · Library title", "プレビュー · 登録タイトル")));
    title_ = new QLineEdit(title);
    title_->setModified(manual);
    right->addWidget(title_);
    art_ = Note(right);
    art_->setAlignment(Qt::AlignCenter);
    art_->hide();
    preview_ = new QPlainTextEdit;
    preview_->setReadOnly(true);
    right->addWidget(preview_, 1);
    auto* actions = new QHBoxLayout;
    page->addLayout(actions);
    skip_ = new QPushButton(Ui("跳过封面", "Skip cover", "表紙をスキップ"));
    skip_->hide();
    actions->addWidget(skip_);
    actions->addStretch();
    auto* cancel = new QPushButton(Ui("返回", "Back", "戻る"));
    actions->addWidget(cancel);
    save_ = new QPushButton(Ui("确认添加并关联", "Add and link", "追加して連携"));
    save_->setObjectName("primary");
    actions->addWidget(save_);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(save_, &QPushButton::clicked, this, &QDialog::accept);
    connect(skip_, &QPushButton::clicked, this,
            [this]
            {
                ++request_;
                skip_->hide();
                art_->hide();
                Preview();
            });
    connect(title_, &QLineEdit::textEdited, this,
            [this]
            {
                save_->setEnabled(!confirmed_.empty() && skip_->isHidden() && !Title().empty());
            });
    auto* primary =
        new QCheckBox(SourceName(selected.source) + "  ·  " + QString::fromStdString(selected.external_id));
    sites_->addWidget(primary);
    Note(sites_)->setText(SubjectTitles(selected).join("  ·  ") + "\n" + ReleaseInfo(selected));
    connect(primary, &QCheckBox::toggled, this,
            [this](bool checked)
            {
                if (checked)
                {
                    confirmed_[selected_.source] = selected_;
                }
                else
                {
                    confirmed_.erase(selected_.source);
                }
                Preview();
            });
    primary->setChecked(true);
}

void LinkReview::Update(const QString& progress, const QSet<QString>& available, const Subjects& hits)
{
    progress_->setText(progress);
    // 已核对的站点保持原位，慢站完成时只追加新行。
    for (const auto& provider : MetadataSources())
    {
        const auto key = QString::fromUtf8(provider.key);
        const auto site = key.toStdString();
        if (!available.contains(key) || site == selected_.source || shown_.contains(key))
        {
            continue;
        }
        shown_.insert(key);
        Subjects choices;
        const auto ref = selected_.references.find(site);
        if (ref != selected_.references.end() && ValidExternalId(site, ref->second))
        {
            choices.emplace_back(site, ref->second);
        }
        for (const auto& hit : hits)
        {
            if (hit.source != site)
            {
                continue;
            }
            if (!choices.empty() && choices.front().external_id == hit.external_id)
            {
                choices.front() = hit;
                continue;
            }
            choices.push_back(hit);
        }
        if (!choices.empty())
        {
            AddSite(site, std::move(choices));
        }
    }
}

void LinkReview::AddSite(const std::string& site, Subjects choices)
{
    const auto rank = [&](const Subject& hit)
    {
        return CompareSubjects(selected_, hit).Rank();
    };
    std::ranges::stable_sort(choices, std::greater<>(), rank);
    const bool namesakes =
        std::ranges::count_if(choices,
                              [&](const Subject& hit)
                              {
                                  return CompareSubjects(selected_, hit).title == Evidence::Same;
                              }) > 1;
    auto* check = new QCheckBox(SourceName(site));
    check->setObjectName(QString::fromStdString(site));
    sites_->addSpacing(14);
    sites_->addWidget(check);
    auto* box = new QComboBox;
    box->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    for (const auto& hit : choices)
    {
        box->addItem(SubjectLabel(hit).simplified(), QString::fromStdString(hit.external_id));
    }
    sites_->addWidget(box);
    auto* note = Note(sites_);
    struct Choice
    {
        Subject subject;
        unsigned request = 0;
    };
    auto detail = std::make_shared<Choice>();
    connect(check, &QCheckBox::toggled, this,
            [this, check, site, detail]
            {
                if (check->isChecked())
                {
                    confirmed_[site] = detail->subject;
                }
                else
                {
                    confirmed_.erase(site);
                }
                Preview();
            });
    box->setCurrentIndex(-1);
    connect(box, &QComboBox::currentIndexChanged, this,
            [this, box, check, site, note, detail, namesakes]
            {
                check->setChecked(false);
                check->setEnabled(false);
                note->setText(Ui("正在核对详情…", "Checking details…", "詳細を確認中…"));
                const auto id = box->currentData().toString().toStdString();
                check->setText(SourceName(site) + "  ·  " + QString::fromStdString(id));
                RunAsync(
                    *this,
                    [fetch = sources_.fetch, site, id]
                    {
                        return fetch(site, id);
                    },
                    [this, check, note, detail, namesakes, token = ++detail->request](Result<Subject> result)
                    {
                        if (token != detail->request)
                        {
                            return;
                        }
                        if (const auto* error = std::get_if<Error>(&result))
                        {
                            note->setText(QString::fromStdString(error->message));
                            return;
                        }
                        detail->subject = std::get<Subject>(std::move(result));
                        const auto info = SubjectTitles(detail->subject).join("  ·  ") + "\n" +
                                          ReleaseInfo(detail->subject);
                        note->setText(info + "\n" +
                                      EvidenceText(CompareSubjects(selected_, detail->subject), namesakes));
                        check->setEnabled(true);
                    });
            });
    box->setCurrentIndex(0);
}

Subjects LinkReview::Confirmed() const
{
    Subjects result;
    for (const auto& [site, subject] : confirmed_)
    {
        result.push_back(subject);
    }
    return result;
}

std::string LinkReview::Title() const
{
    return title_->text().trimmed().toStdString();
}

void LinkReview::Preview()
{
    const auto info = MergeMetadata(Metadata(), order_, Confirmed());
    preview_->setPlainText(MetadataPreview(info));
    if (!title_->isModified())
    {
        Subject merged;
        for (const auto& [key, field] : info.fields)
        {
            merged.fields[key] = field.value;
        }
        // 主条目可能仅在搜索响应中带有译名，单独选择时沿用已核对的登记标题。
        const bool primaryOnly = confirmed_.size() == 1 && confirmed_.contains(selected_.source);
        title_->setText(primaryOnly ? originalTitle_ : SubjectTitles(merged).value(0, originalTitle_));
    }
    const auto image = info.fields.find("cover");
    const auto url = image == info.fields.end() ? std::string() : image->second.value;
    if (url != url_ || url.empty())
    {
        ShowCover(url);
    }
    save_->setEnabled(!confirmed_.empty() && skip_->isHidden() && !Title().empty());
}

void LinkReview::ShowCover(const std::string& url)
{
    ++request_;
    url_ = url;
    cover = QImage();
    art_->clear();
    art_->hide();
    skip_->hide();
    const auto display = [this](const QImage& image)
    {
        cover = image;
        if (!cover.isNull())
        {
            art_->setPixmap(
                QPixmap::fromImage(cover.scaled(310, 152, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
            art_->show();
        }
    };
    if (url.empty() || (selected_.fields.contains("cover") && selected_.fields.at("cover") == url))
    {
        // 用户在第一步跳过的图片不再下载。
        if (confirmed_.contains(selected_.source))
        {
            display(original_);
        }
        return;
    }
    skip_->show();
    art_->show();
    art_->setText(Ui("正在获取封面…", "Loading cover…", "表紙を取得中…"));
    RunAsync(
        *this,
        [fetch = sources_.cover, url]
        {
            const auto bytes = fetch(url);
            const auto* data = std::get_if<std::string>(&bytes);
            return data ? DecodeCover(*data) : QImage();
        },
        [this, token = request_, display](const QImage& image)
        {
            if (token == request_)
            {
                skip_->hide();
                display(image);
                if (image.isNull())
                {
                    art_->setText(Ui("封面获取失败", "Cover unavailable", "表紙を取得できません"));
                }
                save_->setEnabled(!confirmed_.empty() && !Title().empty());
            }
        });
}
