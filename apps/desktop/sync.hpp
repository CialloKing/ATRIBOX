#pragma once

#include "application/sync.hpp"
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class QDialog;
class QLabel;
class QComboBox;
class QWidget;
class QString;
void SyncProviders(QComboBox& providers);
QString AddSyncTarget(QWidget& parent, const atri::Sync& service, int provider = 0);
void SelectSyncGames(QWidget& page, const std::vector<std::string>& games);
void ConfigureSyncTarget(QWidget& parent, const atri::Sync& service, const atri::Sync::Json& target);
QWidget* CreateSyncPage(QWidget& parent, const std::filesystem::path& file);
void SyncCenter(QWidget& parent, const std::filesystem::path& file);
void AddSyncModules(QComboBox& modules);
QString SyncRouteLabel(const atri::Sync::Json& options);
void PreviewSync(QDialog& dialog, QLabel& status, const atri::Sync& service, atri::SyncRequest request,
                 std::function<void()> reload, const atri::Sync::Json* rows = nullptr);
QString SyncLabel(const std::string& state);
QString SyncFailureText(const atri::Sync::Json& state);
QString SyncMetadataNotice(const atri::Sync::Json& preview);

void EditSyncRoutes(QWidget& parent, const std::filesystem::path& file, const std::vector<std::string>& games,
                    const std::string& selected = "");
void ManageSync(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                const std::string& edition, const std::string& gameId = "",
                const std::string& selectedTarget = "", const std::string& selectedModules = "",
                const std::string& selectedSnapshot = "");
void SyncLibrary(QWidget& parent, const std::filesystem::path& file, const std::string& remote,
                 const std::string& edition, bool canList);
#ifdef _WIN32
bool RestoreInstallation(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                         const std::string& remote, const std::string& batch, const std::string& policy);
bool ChooseProgress(QWidget& parent, const std::filesystem::path& file, const std::string& installation);
#endif
