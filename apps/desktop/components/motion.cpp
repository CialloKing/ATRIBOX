#include "motion.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QPainter>
#include <QPushButton>
#include <QTabBar>
#include <QToolButton>
#include <QVariantAnimation>

namespace motion
{
namespace
{
constexpr auto animationName = "uiMotion";
bool enabled = true;

// 只绘制一层纯色，不截取旧页面，也不会把隐私作品保存在过渡位图中。
class Overlay final : public QWidget
{
  public:
    Overlay(QWidget& target, bool page) : QWidget(&target), page_(page)
    {
        setObjectName("motionOverlay");
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
    }

    void Fade(int duration, double target)
    {
        setGeometry(parentWidget()->rect());
        show();
        raise();
        Animate(*this, duration, page_ ? 0.75 : opacity_, target,
                [this](double value)
                {
                    opacity_ = value;
                    if (value > 0)
                    {
                        update();
                    }
                    else
                    {
                        hide();
                    }
                });
    }

  private:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setOpacity(opacity_);
        if (page_)
        {
            painter.fillRect(rect(), palette().window());
            return;
        }
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(parentWidget()->palette().buttonText());
        painter.drawRoundedRect(rect(), 7, 7);
    }

    double opacity_ = 0;
    bool page_;
};

void Feedback(QWidget& widget, bool hover, bool pressed)
{
    auto* layer =
        static_cast<Overlay*>(widget.findChild<QWidget*>("motionOverlay", Qt::FindDirectChildrenOnly));
    if (!enabled || !widget.isEnabled() || !widget.isVisible())
    {
        if (layer)
        {
            layer->hide();
        }
        return;
    }
    if (!layer)
    {
        layer = new Overlay(widget, false);
    }
    layer->Fade(pressed ? 70 : 100, pressed ? 0.20 : hover ? 0.09 : 0.0);
}

QRect MarkerRect(const QTabBar& bar)
{
    const auto tab = bar.tabRect(bar.currentIndex());
    return QRect(tab.left(), tab.bottom() - 2, tab.width(), 3);
}

void WatchTabs(QTabBar& bar)
{
    auto* mark = new QWidget(&bar);
    mark->setObjectName("tabIndicator");
    mark->setAttribute(Qt::WA_TransparentForMouseEvents);
    mark->setGeometry(MarkerRect(bar));
    mark->show();
    QObject::connect(&bar, &QTabBar::currentChanged, mark,
                     [mark, &bar]
                     {
                         const auto start = mark->geometry();
                         const auto end = MarkerRect(bar);
                         Animate(*mark, 160, 0, 1,
                                 [mark, start, end](double t)
                                 {
                                     mark->setGeometry(
                                         qRound(start.x() + t * (end.x() - start.x())), end.y(),
                                         qRound(start.width() + t * (end.width() - start.width())), 3);
                                 });
                     });
}

// 展示时只接线一次，复用页面、切换语言或重建主题都不会叠加响应。
class Events final : public QObject
{
  public:
    explicit Events(QObject* parent) : QObject(parent)
    {
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        const auto type = event->type();
        if (type == QEvent::Show)
        {
            if (auto* dialog = qobject_cast<QDialog*>(object); dialog && dialog->isWindow())
            {
                if (enabled && qApp->platformName() != "offscreen")
                {
                    Animate(*dialog, 150, 0.55, 1,
                            [dialog](double value)
                            {
                                dialog->setWindowOpacity(value);
                            });
                }
            }
            else if (auto* tabs = qobject_cast<QTabBar*>(object))
            {
                if (!tabs->findChild<QWidget*>("tabIndicator", Qt::FindDirectChildrenOnly))
                {
                    WatchTabs(*tabs);
                }
            }
        }
        else if (type == QEvent::Paint)
        {
            if (auto* tabs = qobject_cast<QTabBar*>(object))
            {
                // 标签文字、可见性和横向滚动都可能改变 tabRect，但不会触发 currentChanged。
                auto* mark = tabs->findChild<QWidget*>("tabIndicator", Qt::FindDirectChildrenOnly);
                if (mark && !mark->findChild<QVariantAnimation*>(animationName))
                {
                    mark->setGeometry(MarkerRect(*tabs));
                }
            }
        }
        else if (type == QEvent::Enter || type == QEvent::Leave || type == QEvent::MouseButtonPress ||
                 type == QEvent::MouseButtonRelease || type == QEvent::EnabledChange)
        {
            if (enabled && (qobject_cast<QPushButton*>(object) || qobject_cast<QToolButton*>(object)))
            {
                auto& button = *static_cast<QAbstractButton*>(object);
                const bool hover = type == QEvent::Enter || (type != QEvent::Leave && button.underMouse());
                Feedback(button, hover, type == QEvent::MouseButtonPress);
            }
        }
        return false;
    }
};
} // namespace

bool Enabled()
{
    return enabled;
}

void Configure(bool allowMotion)
{
    static auto* events = new Events(qApp);
    qApp->installEventFilter(events);
    enabled = allowMotion;
    for (auto effect : {Qt::UI_AnimateMenu, Qt::UI_FadeMenu, Qt::UI_AnimateCombo, Qt::UI_AnimateTooltip,
                        Qt::UI_FadeTooltip, Qt::UI_AnimateToolBox})
    {
        QApplication::setEffectEnabled(effect, enabled);
    }
    if (!enabled)
    {
        // 关掉动效时将进行中的过渡落到终点，不能把侧栏宽度、透明度等留在半途中。
        for (auto* widget : QApplication::allWidgets())
        {
            if (auto* animation =
                    widget->findChild<QVariantAnimation*>(animationName, Qt::FindDirectChildrenOnly))
            {
                animation->setCurrentTime(animation->duration());
            }
            if (widget->objectName() == "motionOverlay")
            {
                widget->hide();
            }
        }
    }
}

void Animate(QWidget& owner, int milliseconds, double from, double to, std::function<void(double)> render)
{
    // 同一控件连续触发时，用当前值重新起步，不排队回放过时的动画。
    if (auto* previous = owner.findChild<QVariantAnimation*>(animationName, Qt::FindDirectChildrenOnly))
    {
        previous->setObjectName({});
        previous->stop();
    }
    if (!enabled || !owner.isVisible() || from == to)
    {
        render(to);
        return;
    }
    render(from);
    auto* animation = new QVariantAnimation(&owner);
    animation->setObjectName(animationName);
    animation->setDuration(milliseconds);
    animation->setStartValue(from);
    animation->setEndValue(to);
    animation->setEasingCurve(QEasingCurve::OutCubic);
    QObject::connect(animation, &QVariantAnimation::valueChanged, &owner,
                     [render = std::move(render)](const QVariant& value)
                     {
                         render(value.toDouble());
                     });
    animation->start(QAbstractAnimation::DeleteWhenStopped);
}

void ShowPage(QWidget& page)
{
    if (enabled && page.isVisible())
    {
        auto* overlay =
            static_cast<Overlay*>(page.findChild<QWidget*>("motionOverlay", Qt::FindDirectChildrenOnly));
        if (!overlay)
        {
            overlay = new Overlay(page, true);
        }
        overlay->Fade(180, 0);
    }
}
} // namespace motion
