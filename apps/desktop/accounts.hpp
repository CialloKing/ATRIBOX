#pragma once

#include <filesystem>
#include <functional>
#include <string>

class QString;
class QWidget;

QWidget* ExternalAccounts(const std::filesystem::path& file, const std::function<void()>& refresh);
QString BangumiField(const std::string& field);
void ManageBangumi(QWidget* parent, const std::filesystem::path& file);
