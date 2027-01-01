#pragma once

#include "application/batch_metadata.hpp"

#include <QImage>
#include <QStringList>

class QSettings;
class QWidget;

using ImportSources = atri::MetadataRequests;

inline constexpr int maxSearchTitles = 3;
QStringList ImportSearchTerms(const std::vector<std::string>& titles);

struct ImportResult
{
    // 多选交给批量清单继续预览，单作品窗口不写入。
    QStringList paths;
    QString source;
    std::string id;
    QImage cover;
    // 选择已有作品只请求打开关联窗口，尚未写入任何安装实例。
    std::string existingId;
    QString program;
    bool saveRules = false;
#ifdef _WIN32
    bool launchArguments = false;
#endif
};

ImportResult ImportGame(QWidget* parent, const atri::Library& library, QSettings& settings,
                        const QString& path, const ImportSources& sources = ImportSources(),
                        bool manual = false);
