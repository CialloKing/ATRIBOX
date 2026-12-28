#include "settings_group.hpp"
#include "motion.hpp"
#include "widgets.hpp"

#include <QBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QMouseEvent>

namespace desktop
{
namespace
{
// 标签与开关分列后仍允许点击文字，长名称可随窗口换行。
class OptionLabel final : public QLabel
{
  public:
    OptionLabel(const QString& text, QWidget* field) : QLabel(text)
    {
        setTextFormat(Qt::PlainText);
        setWordWrap(true);
        setBuddy(field);
    }

  protected:
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (auto* check = qobject_cast<QCheckBox*>(buddy());
            check && event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()))
        {
            check->click();
            return;
        }
        QLabel::mouseReleaseEvent(event);
    }
};

QString OptionText(QLayoutItem* item)
{
    QStringList words;
    if (auto* layout = item->layout())
    {
        for (int i = 0; i < layout->count(); ++i)
        {
            words << OptionText(layout->itemAt(i));
        }
    }
    else if (auto* combo = qobject_cast<QComboBox*>(item->widget()))
    {
        for (int i = 0; i < combo->count(); ++i)
        {
            words << combo->itemText(i);
        }
    }
    else if (auto* widget = item->widget())
    {
        words << widget->property("text").toString();
        if (widget->layout())
        {
            words << OptionText(widget->layout());
        }
    }
    return words.join(' ');
}
} // namespace

SettingsGroup::SettingsGroup(QVBoxLayout* page, const QString& title)
{
    setObjectName("settingsGroup");
    setAccessibleName(title);
    auto* group = new QVBoxLayout(this);
    group->setContentsMargins(0, 0, 0, 0);
    group->setSpacing(9);
    auto* heading = Label(title, TextRole::Body, "settingsHeading");
    group->addWidget(heading);
    auto* card = new QFrame;
    card->setObjectName("settingsCard");
    rows_ = new QVBoxLayout(card);
    rows_->setContentsMargins(18, 1, 18, 1);
    rows_->setSpacing(0);
    group->addWidget(card);
    page->addWidget(this);
}

QLabel* SettingsGroup::Add(const QString& label, QWidget* field, const QString& description)
{
    auto* row = Row();
    auto* text = new QVBoxLayout;
    text->setSpacing(4);
    auto* title = new OptionLabel(label, field);
    text->addWidget(title);
    if (!description.isEmpty())
    {
        text->addWidget(Caption(description));
        field->setAccessibleDescription(description);
    }
    row->addLayout(text, 1);
    if (auto* check = qobject_cast<QCheckBox*>(field))
    {
        field->setProperty("settingSwitch", true);
        field->setAccessibleName(label);
        connect(check, &QCheckBox::toggled, check,
                [check](bool checked)
                {
                    const auto current = check->property("switchPosition");
                    motion::Animate(*check, 150, current.isValid() ? current.toDouble() : !checked, checked,
                                    [check](double position)
                                    {
                                        check->setProperty("switchPosition", position);
                                        check->update();
                                    });
                });
    }
    else
    {
        field->setMinimumWidth(184);
        field->setMaximumWidth(238);
    }
    row->addWidget(field);
    return title;
}

void SettingsGroup::Add(QWidget* widget)
{
    auto* row = Row();
    if (auto* button = qobject_cast<QPushButton*>(widget))
    {
        if (!button->property("role").isValid())
        {
            SetRole(*button, ButtonRole::Tertiary);
        }
        row->addWidget(button, 0, Qt::AlignLeft);
    }
    else
    {
        row->addWidget(widget);
    }
}

QHBoxLayout* SettingsGroup::Row()
{
    auto* row = new QFrame;
    row->setObjectName("settingRow");
    if (rows_->count())
    {
        rows_->addWidget(Divider());
    }
    rows_->addWidget(row);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 11, 0, 11);
    layout->setSpacing(16);
    row->setMinimumHeight(58);
    return layout;
}

bool SettingsGroup::Filter(const QString& term)
{
    const bool entire = term.isEmpty() || accessibleName().contains(term, Qt::CaseInsensitive);
    bool any = false;
    QWidget* divider = nullptr;
    for (int row = 0; row < rows_->count(); ++row)
    {
        auto* entry = rows_->itemAt(row)->widget();
        if (entry->objectName() == "divider")
        {
            divider = entry;
            continue;
        }
        const bool match = entire || OptionText(entry->layout()).contains(term, Qt::CaseInsensitive);
        entry->setVisible(match);
        if (divider)
        {
            divider->setVisible(match && any);
        }
        any |= match;
    }
    setVisible(any);
    return any;
}
} // namespace desktop
