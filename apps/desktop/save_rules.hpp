#pragma once
#include "application/batch_edit.hpp"
#include "application/saves.hpp"

#include <QString>
#include <functional>

class QWidget;

#ifdef Q_OS_WIN
atri::Saves::Json MonitorSaveFiles(QWidget& parent, const atri::Saves& saves, const std::string& installation,
                                   std::int64_t revision, const std::function<void()>& launch,
                                   const atri::Saves::Json& report = nullptr);
void EditBackupOptions(QWidget& parent, const atri::Library& library,
                       const std::vector<atri::EditTarget>& targets);
#endif

QString SaveCandidateLabel(const atri::Saves::Json& item);
bool SaveRootsOverlap(const atri::Saves::Json& first, const atri::Saves::Json& second);
QString SaveLocations(const atri::Saves::Json& preview);
bool EditSaveRules(QWidget& parent, const atri::Saves& saves, const atri::Saves::Json& info,
                   const QString& executable, const std::function<void()>& launch = {},
                   const atri::Saves::Json& selectedRoots = atri::Saves::Json::array());
