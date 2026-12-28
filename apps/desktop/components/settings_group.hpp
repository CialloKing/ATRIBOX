#pragma once

#include <QWidget>

class QHBoxLayout;
class QLabel;
class QVBoxLayout;

namespace desktop
{
class SettingsGroup final : public QWidget
{
    Q_OBJECT

  public:
    SettingsGroup(QVBoxLayout* page, const QString& title);
    QLabel* Add(const QString& label, QWidget* field, const QString& description = {});
    void Add(QWidget* widget);
    bool Filter(const QString& term);

  private:
    QHBoxLayout* Row();
    QVBoxLayout* rows_;
};
} // namespace desktop
