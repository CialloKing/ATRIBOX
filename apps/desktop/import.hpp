#pragma once

#include "application/batch_metadata.hpp"

#include <QImage>

class QSettings;
class QWidget;

using ImportSources = atri::MetadataRequests;

struct ImportResult
{
    QString batchFolder;
    std::string id;
    QImage cover;
};

ImportResult ImportGame(QWidget* parent, const atri::Library& library, QSettings& settings,
                        const QString& path, const ImportSources& sources = ImportSources());
