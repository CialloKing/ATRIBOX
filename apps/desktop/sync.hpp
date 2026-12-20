#pragma once

#include <filesystem>
#include <string>

class QWidget;

void ManageSync(QWidget& parent, const std::filesystem::path& file, const std::string& installation,
                const std::string& edition);
