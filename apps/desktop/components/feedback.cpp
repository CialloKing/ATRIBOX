#include "feedback.hpp"
#include "motion.hpp"

#include <QApplication>
#include <QIconEngine>
#include <QLabel>
#include <QPainter>
#include <QTimer>

// 和侧栏共用逻辑坐标与主题色，不依赖系统字体的特殊符号或额外的图像插件。
namespace
{
// 跟随系统切换明暗主题时，已有按钮也用最新调色板重新绘制图标。
class SymbolEngine final : public QIconEngine
{
  public:
    SymbolEngine(Glyph glyph, QPalette::ColorRole role) : glyph_(glyph), role_(role)
    {
    }

    QIconEngine* clone() const override
    {
        return new SymbolEngine(*this);
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        paint(&painter, result.rect(), mode, state);
        return result;
    }

    void paint(QPainter* target, const QRect& rect, QIcon::Mode mode, QIcon::State) override
    {
        QPainter& painter = *target;
        painter.save();
        painter.translate(rect.topLeft());
        painter.scale(rect.width() / 20.0, rect.height() / 20.0);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto color = qApp->palette().color(mode == QIcon::Disabled ? QPalette::PlaceholderText : role_);
        const auto glyph = glyph_;
        painter.setPen(QPen(color, 1.7, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        switch (glyph)
        {
        case Glyph::Chevron:
            painter.drawPolyline(QPolygon() << QPoint(5, 8) << QPoint(10, 13) << QPoint(15, 8));
            break;
        case Glyph::Search:
            painter.drawEllipse(QPointF(8, 8), 6, 6);
            painter.drawLine(13, 13, 18, 18);
            break;
        case Glyph::Info:
            painter.drawEllipse(QPointF(10, 10), 8, 8);
            painter.drawPoint(10, 6);
            painter.drawLine(10, 10, 10, 14);
            break;
        case Glyph::More:
            painter.setBrush(color);
            for (int x : {4, 10, 16})
            {
                painter.drawEllipse(QPointF(x, 10), 0.8, 0.8);
            }
            break;
        case Glyph::Play:
            painter.setBrush(color);
            painter.drawPolygon(QPolygon() << QPoint(5, 3) << QPoint(16, 10) << QPoint(5, 17));
            break;
        case Glyph::Star:
        case Glyph::Saved:
            if (glyph == Glyph::Saved)
            {
                painter.setBrush(color);
            }
            painter.drawPolygon(QPolygon() << QPoint(10, 2) << QPoint(13, 7) << QPoint(18, 8)
                                           << QPoint(14, 12) << QPoint(15, 18) << QPoint(10, 15)
                                           << QPoint(5, 18) << QPoint(6, 12) << QPoint(2, 8) << QPoint(7, 7));
            break;
        case Glyph::Plus:
            painter.drawLine(10, 3, 10, 17);
            painter.drawLine(3, 10, 17, 10);
            break;
        default:
            painter.translate(10, 10);
            painter.rotate(glyph == Glyph::Back ? -90 : glyph == Glyph::Down ? 180 : 0);
            painter.drawLine(0, -7, 0, 7);
            painter.drawPolyline(QPolygon() << QPoint(-6, -1) << QPoint(0, -7) << QPoint(6, -1));
        }
        painter.restore();
    }

  private:
    Glyph glyph_;
    QPalette::ColorRole role_;
};
} // namespace

QIcon Symbol(Glyph glyph, bool primary)
{
    return QIcon(new SymbolEngine(glyph, primary ? QPalette::HighlightedText : QPalette::ButtonText));
}

void Notify(QWidget& window, const QString& message)
{
    auto* bar = window.findChild<QLabel*>("notification", Qt::FindDirectChildrenOnly);
    if (!bar)
    {
        bar = new QLabel(&window);
        bar->setObjectName("notification");
        bar->setTextFormat(Qt::PlainText);
        bar->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* timer = new QTimer(bar);
        timer->setSingleShot(true);
        QObject::connect(timer, &QTimer::timeout, bar, &QWidget::hide);
    }
    bar->setText(message);
    bar->adjustSize();
    const QPoint position((window.width() - bar->width()) / 2, window.height() - bar->height() - 22);
    bar->show();
    bar->raise();
    motion::Animate(*bar, 200, 22, 0,
                    [bar, position](double offset)
                    {
                        bar->move(position + QPoint(0, qRound(offset)));
                    });
    bar->findChild<QTimer*>()->start(2400);
}
