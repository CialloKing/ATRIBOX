#pragma once

#include "components/appearance.hpp"

class QImage;
class QSettings;
class QWidget;

bool EditTheme(QWidget& parent, CustomTheme& theme, const QImage& cover);
void ApplyTheme(const QSettings& settings);
