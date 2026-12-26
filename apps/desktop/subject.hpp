#pragma once

#include "application/recognition.hpp"
#include "application/sources.hpp"
#include "ui.hpp"

#include <QComboBox>
#include <QSettings>
#include <QStringList>

#include <initializer_list>

inline constexpr auto defaultMetadataSource = "hikarinagi";

inline void SelectMetadataSource(QComboBox& sources, const QString& preferred)
{
    // 站点注册顺序也用于字段合并，桌面默认选择不能依赖列表首项。
    const int index = sources.findData(preferred);
    sources.setCurrentIndex(index >= 0 ? index : sources.findData(defaultMetadataSource));
}

inline atri::MetadataLanguage PreferredLanguage(const QSettings& settings)
{
    using atri::MetadataLanguage;
    const auto language = settings.value("metadataLanguage").toString();
    if (language == "zh-Hans")
    {
        return MetadataLanguage::Chinese;
    }
    if (language == "en")
    {
        return MetadataLanguage::English;
    }
    return language == "ja" ? MetadataLanguage::Japanese : MetadataLanguage::Default;
}

inline QString SubjectField(const atri::Subject& item, const char* name)
{
    const auto found = item.fields.find(name);
    return found == item.fields.end() ? QString() : QString::fromStdString(found->second);
}

inline QString SubjectSummary(const atri::Subject& item, std::initializer_list<const char*> fields)
{
    QStringList parts;
    for (const auto* field : fields)
    {
        const auto text = SubjectField(item, field).simplified();
        if (!text.isEmpty() && !parts.contains(text))
        {
            parts << text;
        }
    }
    return parts.join("  ·  ");
}

inline bool IsLatinTitle(const QString& title)
{
    // 日文游戏也会用全英文原名。按标题本身判断，数字和标点不影响识别。
    bool latin = false;
    for (const auto ch : title.toUcs4())
    {
        if (!QChar::isLetter(ch))
        {
            continue;
        }
        if (QChar::script(ch) != QChar::Script_Latin)
        {
            return false;
        }
        latin = true;
    }
    return latin;
}

inline QStringList SubjectTitles(const atri::Subject& item, const atri::Subject* match = nullptr,
                                 atri::MetadataLanguage language = atri::MetadataLanguage::Default)
{
    // 详情有时会省略搜索结果里的译名。只用同一条目补缺，不改写准备关联的来源资料。
    const auto title = [&](const char* field)
    {
        const auto text = SubjectField(item, field).simplified();
        if (text.isEmpty() && match && match->source == item.source && match->external_id == item.external_id)
        {
            return SubjectField(*match, field).simplified();
        }
        return text;
    };
    const auto original = title("original");
    QStringList titles;
    titles << title("name_cn") << title("english");
    if (IsLatinTitle(original))
    {
        titles.prepend(original);
    }
    else
    {
        titles.append(original);
    }
    // 只有明确选择资料语言时才调整候选顺序。原名不一定是日语，不把它写成日文译名。
    if (language != atri::MetadataLanguage::Default)
    {
        const auto* key = language == atri::MetadataLanguage::Chinese   ? "name_cn"
                          : language == atri::MetadataLanguage::English ? "english"
                                                                        : "original";
        titles.prepend(title(key));
    }
    titles.removeAll(QString());
    titles.removeDuplicates();
    return titles;
}

inline QString SubjectLabel(const atri::Subject& item, atri::MetadataLanguage language)
{
    return SubjectTitles(item, nullptr, language).join("  ·  ") + "\n" +
           QString::fromStdString(item.external_id) + "   " +
           SubjectSummary(item, {"released", "developer", "edition"});
}

inline atri::Subject LocalSubject(const atri::Metadata& info, const std::string& title)
{
    atri::Subject item;
    item.references = info.external_ids;
    for (const auto& [key, value] : info.fields)
    {
        item.fields[key] = value.value;
    }
    item.fields["aliases"] += "\n" + title;
    return item;
}

inline QStringList FieldLabels()
{
    return QStringList() << Ui("中文名", "Chinese title", "中国語名") << Ui("原名", "Original title", "原題")
                         << Ui("英文名", "English title", "英語名") << Ui("别名", "Aliases", "別名")
                         << Ui("简介", "Description", "概要") << Ui("厂商", "Developer", "メーカー")
                         << Ui("发售日", "Release date", "発売日") << Ui("发行版本", "Edition", "バージョン")
                         << Ui("封面", "Cover", "表紙") << Ui("背景图", "Background", "背景")
                         << Ui("标签", "Tags", "タグ") << Ui("角色", "Characters", "キャラクター")
                         << Ui("声优", "Cast", "声優") << Ui("相关作品", "Related games", "関連作品")
                         << Ui("评分", "Rating", "評価")
                         << Ui("角色图片", "Character images", "キャラクター画像");
}

inline QString SourceName(const std::string& key)
{
    if (key == "manual")
    {
        return Ui("手工", "Manual", "手動");
    }
    if (key == "merged")
    {
        return Ui("合并标签", "Merged tags", "統合タグ");
    }
    if (key == "vndb-release")
    {
        return Ui("VNDB 发行版", "VNDB Release", "VNDB リリース");
    }
    if (key == "erogamescape")
    {
        return Ui("批评空间（经 NextMoe）", "ErogameScape via NextMoe", "批評空間（NextMoe 経由）");
    }
    if (key == "touchgal")
    {
        return Ui("TouchGal（需令牌）", "TouchGal (token required)", "TouchGal（トークン必須）");
    }
    if (key == "nextmoe")
    {
        return Ui("鲲 Galgame / NextMoe", "NextMoe", "NextMoe");
    }
    for (const auto& provider : atri::MetadataSources())
    {
        if (key == provider.key)
        {
            return provider.name;
        }
    }
    return QString::fromStdString(key);
}

inline QString SourceValue(const std::string& field, const std::string& site, const std::string& value)
{
    const auto text = QString::fromStdString(value);
    if (field != "rating" || site == "manual")
    {
        return text;
    }
    const auto maximum = atri::RatingMaximum(site);
    if (!maximum)
    {
        return text + Ui("（原分，量表未知）", " (original, scale unknown)", "（元の値、満点不明）");
    }
    return (site == "steam" ? "Metacritic  " : "") + text + " / " + QString::number(maximum);
}

inline QString EvidenceText(const atri::MatchEvidence& match, bool namesakes)
{
    using atri::Evidence;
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

inline QString MetadataPreview(const atri::Metadata& data)
{
    QStringList lines;
    for (const auto& [site, id] : data.external_ids)
    {
        lines << SourceName(site) + "  ·  " + QString::fromStdString(id);
    }
    const auto labels = FieldLabels();
    int index = 0;
    for (const auto& field : atri::MetadataFields())
    {
        const auto label = labels.at(index++);
        const auto append = [&](const std::string& site, const std::string& value)
        {
            lines << "" << label + "  ·  " + SourceName(site) << SourceValue(field, site, value);
        };
        if (data.fields.contains(field))
        {
            const auto& entry = data.fields.at(field);
            append(entry.source, entry.value);
        }
        if (field == "rating" && data.alternatives.contains(field))
        {
            for (const auto& [site, value] : data.alternatives.at(field))
            {
                if (site != "manual")
                {
                    append(site, value);
                }
            }
        }
    }
    return lines.join("\n");
}
