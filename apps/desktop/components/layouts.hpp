#pragma once

#include <QBoxLayout>
#include <QButtonGroup>
#include <QEvent>
#include <QFrame>
#include <QSplitter>

class QLabel;
class QPushButton;

namespace desktop
{
QSplitter* Columns(const QString& name);
QWidget* Pane(QLayout* layout);
void RememberWidths(QSplitter& columns, const QString& settingsFile, const QList<int>& defaults);

// 分栏宽度也会随拖动改变。按当前字体和译文的实际宽度换行，保留每组控件的键盘顺序。
class ToolRow final : public QWidget
{
  public:
    ToolRow() : row_(this)
    {
        row_.setContentsMargins(0, 0, 0, 0);
        row_.addLayout(first, 1);
        row_.addLayout(second);
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    }

    QSize minimumSizeHint() const override
    {
        return QSize(qMax(first->minimumSize().width(), second->minimumSize().width()), sizeHint().height());
    }

    QHBoxLayout* first = new QHBoxLayout;
    QHBoxLayout* second = new QHBoxLayout;

  protected:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest)
        {
            const int required = first->sizeHint().width() + second->sizeHint().width() + row_.spacing();
            row_.setDirection(width() < required ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        }
        return QWidget::event(event);
    }

  private:
    QHBoxLayout row_;
};

class Segments final : public QFrame
{
  public:
    enum Style
    {
        Joined,
        Separate
    };

    explicit Segments(Style style = Joined);
    QPushButton* Add(const QString& text, const QString& name);
    QButtonGroup group;

  private:
    QHBoxLayout row_;
};

enum class MetricSize
{
    Compact,
    Large
};

QLabel* AddMetric(QBoxLayout* parent, const QString& name, const QString& value, const QString& hint = {},
                  MetricSize size = MetricSize::Large);
QVBoxLayout* SetupCard(QFrame& card, const QString& title, QWidget* trailing = nullptr,
                       const QString& titleName = {});
QVBoxLayout* AddCard(QBoxLayout* parent, const QString& title, QWidget* trailing = nullptr);
} // namespace desktop
