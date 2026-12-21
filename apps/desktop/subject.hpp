#pragma once

#include "application/metadata.hpp"

#include <QStringList>

#include <initializer_list>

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

inline QStringList SubjectTitles(const atri::Subject& item, const atri::Subject* match = nullptr)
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
    titles.removeAll(QString());
    titles.removeDuplicates();
    return titles;
}

inline QString SubjectLabel(const atri::Subject& item)
{
    return SubjectTitles(item).join("  ·  ") + "\n" + QString::fromStdString(item.external_id) + "   " +
           SubjectSummary(item, {"released", "developer"});
}
