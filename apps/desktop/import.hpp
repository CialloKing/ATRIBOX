#pragma once

#include "application/batch_metadata.hpp"

#include <QImage>

class QSettings;
class QWidget;

using ImportSources = atri::MetadataRequests;

struct ImportResult
{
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
