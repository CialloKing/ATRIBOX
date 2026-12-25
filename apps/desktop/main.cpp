#include "application/backups.hpp"
#include "application/profile.hpp"
#include "application/sync.hpp"
#include "application/worker.hpp"
#include "artwork.hpp"
#include "library_window.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QPixmapCache>
#include <QStyleHints>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setApplicationName(brandName);
    app.setWindowIcon(BrandIcon());
    app.setStyle("Fusion");
    QPixmapCache::setCacheLimit(48 * 1024);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption(QCommandLineOption("data-dir", "本地数据目录", "directory"));
    parser.addOption(QCommandLineOption("import", "预填扫描路径，等待用户确认", "path"));
    parser.addOption(QCommandLineOption("game", "打开可见作品主页，不启动游戏", "id"));
    parser.addOption(QCommandLineOption("show", "直接显示主窗口"));
    parser.addOption(QCommandLineOption("choose-device", "在打开已有游戏库前核对并选择本机设备"));
    parser.process(app);

    std::optional<std::filesystem::path> requested;
    if (parser.isSet("data-dir"))
    {
        requested = FilePath(parser.value("data-dir"));
    }
    const auto directory = atri::DataDirectory(requested);
    if (const auto* error = std::get_if<atri::Error>(&directory))
    {
        QMessageBox::critical(nullptr, brandName, QString::fromStdString(error->message));
        return error->exit_code;
    }
    const auto& folder = std::get<std::filesystem::path>(directory);
    const auto file = folder / "atri.db";
    const auto check = atri::DatabaseBackups(file).Check();
    if (const auto* error = std::get_if<atri::Error>(&check))
    {
        QSettings settings(PathText(folder / "desktop.ini"), QSettings::IniFormat);
        SetUiLanguage(settings.value("language", 0).toInt());
        ManageBackups(nullptr, file, error);
        return error->exit_code;
    }
    if (parser.isSet("choose-device"))
    {
        QSettings settings(PathText(folder / "desktop.ini"), QSettings::IniFormat);
        SetUiLanguage(settings.value("language", 0).toInt());
        if (!ChooseDevice(nullptr, file))
        {
            return 0;
        }
    }
    LibraryWindow window(folder);
    if (!window.property("startInTray").toBool() || parser.isSet("show") || parser.isSet("import") ||
        parser.isSet("choose-device") || parser.isSet("game"))
    {
        window.show();
    }
    if (parser.isSet("game"))
    {
        window.ShowGamePage(parser.value("game"));
    }
    if (parser.isSet("import"))
    {
        window.Scan(parser.value("import"));
    }
#ifdef _WIN32
    const auto schedule = [file](const std::string& event)
    {
        const auto result = atri::Sync(file).Schedule(event);
        if (const auto* queued = std::get_if<bool>(&result); queued && *queued)
        {
            atri::ControlWorker(file, atri::WorkerAction::Start);
        }
    };
    schedule("startup");
    QObject::connect(&app, &QCoreApplication::aboutToQuit, &app,
                     [schedule]
                     {
                         schedule("shutdown");
                     });
#endif
    return app.exec();
}
