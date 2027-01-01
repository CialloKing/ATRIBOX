#pragma once
#include "application/batch_edit.hpp"
#include "application/saves.hpp"

#include <QStringList>
#include <functional>

class QWidget;
class QDir;

#ifdef Q_OS_WIN
struct SaveMonitorSelection
{
    atri::Saves::Json roots = atri::Saves::Json::array();
    bool replace = false;
    bool saved = false;
};

SaveMonitorSelection MonitorSaveFiles(QWidget& parent, const atri::Saves& saves,
                                      const std::string& installation, std::int64_t& revision,
                                      const std::function<void()>& launch,
                                      const atri::Saves::Json* replacementTarget,
                                      const atri::Saves::Json& report = nullptr,
                                      const QString& executable = {});
void EditBackupOptions(QWidget& parent, const atri::Library& library,
                       const std::vector<atri::EditTarget>& targets);
#endif

QString SaveCandidateDetails(const atri::Saves::Json& item);
atri::Saves::Json SavePathRoot(const QDir& game, QString path, const std::string& kind,
                               const std::string& id);
QString SaveRootLabel(const atri::Saves::Json& root);
bool SaveRootsOverlap(const atri::Saves::Json& first, const atri::Saves::Json& second);
QString SaveLocations(const atri::Saves::Json& preview);
QStringList SaveSelectionFiles(const atri::Saves::Json& selection);
bool EditSaveRules(QWidget& parent, const atri::Saves& saves, const atri::Saves::Json& info,
                   const QString& executable, const std::function<void()>& launch = {},
                   const atri::Saves::Json& selectedRoots = atri::Saves::Json::array());
