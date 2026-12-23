#pragma once
#include "application/batch_edit.hpp"
#include "application/saves.hpp"

#include <QString>

class QWidget;

#ifdef Q_OS_WIN
void EditBackupOptions(QWidget& parent, const atri::Library& library,
                       const std::vector<atri::EditTarget>& targets);
#endif

QString SaveLocations(const atri::Saves::Json& preview);
bool EditSaveRules(QWidget& parent, const atri::Saves& saves, const atri::Saves::Json& info,
                   const QString& executable);
