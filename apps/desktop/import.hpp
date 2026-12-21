#pragma once

#include "application/library.hpp"

#include <QImage>
#include <functional>

class QSettings;
class QWidget;

// 网络请求作为值交给后台线程，窗口销毁后不再依赖界面对象。
struct ImportSources
{
    std::function<decltype(atri::SearchSubjects)> search = atri::SearchSubjects;
    std::function<decltype(atri::FetchSubject)> fetch = atri::FetchSubject;
    std::function<decltype(atri::FetchCover)> cover = atri::FetchCover;
};

struct ImportResult
{
    QString batchFolder;
    std::string id;
    QImage cover;
};

ImportResult ImportGame(QWidget* parent, const atri::Library& library, QSettings& settings,
                        const QString& path, const ImportSources& sources = ImportSources());
