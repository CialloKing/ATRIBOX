#pragma once
#include "application/statistics.hpp"

#include <QPushButton>
#include <functional>

class ReportFilter final : public QPushButton
{
  public:
    ReportFilter(const atri::Library& library, bool dated);
    atri::YearFilter query;
    std::function<void()> changed;

  private:
    void Edit();
    void UpdateLabel();
    atri::Library library_;
    bool dated_;
};

QWidget* StoragePage(const atri::Library& library);
void ShowTransferHistory(QWidget& parent, const atri::Library& library, const QString& target);
