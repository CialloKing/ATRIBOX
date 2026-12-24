#pragma once

#include <QLabel>
#include <QPainter>
#include <QStyle>

class CoverPreview : public QLabel
{
  protected:
    void paintEvent(QPaintEvent* event) override
    {
        const auto cover = pixmap();
        if (cover.isNull())
        {
            QLabel::paintEvent(event);
            return;
        }
        // 始终从原图等比绘制，窗口缩放后也保留完整的封面和边缘文字。
        const auto area = contentsRect();
        const auto size = cover.size().scaled(area.size(), Qt::KeepAspectRatio);
        QPainter painter(this);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(QStyle::alignedRect(layoutDirection(), Qt::AlignCenter, size, area), cover);
    }
};
