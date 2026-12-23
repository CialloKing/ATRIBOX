#pragma once

#include <filesystem>
#include <string>
#include <vector>

class QWidget;

void EditSyncRoutes(QWidget& parent, const std::filesystem::path& file, const std::vector<std::string>& games,
                    const std::string& selected = "");
void ManageSync(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                const std::string& edition, const std::string& gameId = "");
void SyncLibrary(QWidget& parent, const std::filesystem::path& file, const std::string& remote,
                 const std::string& edition, bool canList);
#ifdef _WIN32
bool RestoreInstallation(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                         const std::string& remote, const std::string& batch, const std::string& policy);
bool ChooseProgress(QWidget& parent, const std::filesystem::path& file, const std::string& installation);
#endif
