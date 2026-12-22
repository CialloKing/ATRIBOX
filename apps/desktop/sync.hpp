#pragma once

#include <filesystem>
#include <string>

class QWidget;

void ManageSync(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                const std::string& edition);
#ifdef _WIN32
bool ChooseProgress(QWidget& parent, const std::filesystem::path& file, const std::string& installation);
#endif
