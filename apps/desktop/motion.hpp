#pragma once

#include <functional>

class QWidget;

namespace motion
{
void Configure(bool enabled);
bool Enabled();
void Animate(QWidget& owner, int milliseconds, double from, double to, std::function<void(double)> render);
void ShowPage(QWidget& page);
} // namespace motion
