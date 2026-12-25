#pragma once
#include <QLabel>
#include <QPushButton>

namespace desktop
{
inline QString Text(const std::string& value)
{
    return QString::fromStdString(value);
}

inline QLabel* Label(const QString& text, const QString& name = "caption")
{
    auto* label = new QLabel(text);
    label->setObjectName(name);
    label->setTextFormat(Qt::PlainText);
    return label;
}

inline QPushButton* Button(const QString& text, const QString& name = "")
{
    auto* button = new QPushButton(text);
    button->setCursor(Qt::PointingHandCursor);
    button->setObjectName(name);
    return button;
}

} // namespace desktop
