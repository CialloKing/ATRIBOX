#include "application/profile.hpp"
#include "artwork.hpp"
#include "library_window.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QPixmapCache>
#include <QStyleHints>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("AtriBox");
    app.setWindowIcon(BrandIcon());
    app.setStyle("Fusion");
    QPixmapCache::setCacheLimit(48 * 1024);

    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption(QCommandLineOption("data-dir", "本地数据目录", "directory"));
    parser.process(app);

    std::optional<std::filesystem::path> requested;
    if (parser.isSet("data-dir"))
    {
        requested = parser.value("data-dir").toStdWString();
    }
    const auto directory = atri::DataDirectory(requested);
    if (const auto* error = std::get_if<atri::Error>(&directory))
    {
        QMessageBox::critical(nullptr, "AtriBox", QString::fromStdString(error->message));
        return error->exit_code;
    }
    LibraryWindow window(std::get<std::filesystem::path>(directory));
    if (!window.property("startInTray").toBool())
    {
        window.show();
    }
    return app.exec();
}
