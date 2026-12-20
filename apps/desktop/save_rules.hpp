#pragma once
#include "application/saves.hpp"

#include <QString>

class QWidget;

QString SaveLocations(const atri::Saves::Json& preview);
bool EditSaveRules(QWidget& parent, const atri::Saves& saves, const atri::Saves::Json& info,
                   const QString& executable);
