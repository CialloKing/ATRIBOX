#include "application/profile.hpp"
#include "artwork.hpp"
#include "library_window.hpp"

#include <QApplication>
#include <QCommandLineParser>
#include <QMessageBox>
#include <QStyleHints>

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("AtriBox");
    app.styleHints()->setColorScheme(Qt::ColorScheme::Light);
    app.setWindowIcon(BrandIcon());
    app.setStyle("Fusion");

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
    window.show();
    return app.exec();
}
