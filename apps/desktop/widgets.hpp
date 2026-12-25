#pragma once
#include "artwork.hpp"
#include <QLabel>
#include <QPainter>
#include <QPushButton>

namespace desktop
{
class Banner final : public QWidget
{
  public:
    void SetBackdrop(const QString& directory, const QString& id, const QSettings& settings,
                     const QPixmap& cover)
    {
        image_ = GameBackdrop(directory, id, settings);
        if (image_.isNull())
        {
            // 从已经应用隐私和取景设置的展示图提取底色，避免背景泄露原图。
            image_ = cover.scaled(14, 12, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        update();
    }

    void Clear()
    {
        image_ = QPixmap();
        update();
    }

  private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().base());
        painter.drawRoundedRect(rect(), 10, 10);
        PaintCover(painter, rect(), image_, 0.18, true);
    }

    QPixmap image_;
};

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
