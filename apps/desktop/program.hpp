#pragma once

#include "ui.hpp"
#include <QDir>
#include <QFileInfo>
#include <QMimeData>

// 自动识别仅处理 Windows 游戏。快捷方式需要本机 Shell 解析。
#ifdef Q_OS_WIN
inline constexpr auto ScanPatterns = "*.exe *.lnk";
#else
inline constexpr auto ScanPatterns = "*.exe";
#endif

inline bool CanScanProgram(const QFileInfo& file)
{
    return file.isFile() && QDir::match(ScanPatterns, file.fileName());
}

inline QStringList DroppedGames(const QMimeData& data)
{
    QStringList paths;
    for (const auto& url : data.urls())
    {
        if (url.isLocalFile())
        {
            const QFileInfo file(url.toLocalFile());
            if (file.isDir() || CanScanProgram(file))
            {
                paths.append(file.filePath());
            }
        }
    }
    return paths;
}

inline QString ScanFilter()
{
    return QString(Ui("启动程序 (%1)", "Programs (%1)", "プログラム (%1)")).arg(ScanPatterns);
}

inline QString ScanHint()
{
    return QString(
               Ui("可多选程序（%1），或一次拖入多个游戏文件夹。每个文件夹添加一部作品。",
                  "Select multiple programs (%1) or drop several folders. Each folder counts as one game.",
                  "プログラム（%"
                  "1）の複数選択や複数フォルダーのドロップができます。1フォルダーにつき1作品です。"))
        .arg(ScanPatterns);
}

inline bool CanLinkProgram(const QFileInfo& file)
{
#ifdef Q_OS_WIN
    return file.isFile() && QDir::match("*.exe", file.fileName());
#else
    return file.isFile() && file.isExecutable();
#endif
}

inline QString InstallationFilter()
{
#ifdef Q_OS_WIN
    return Ui("应用程序 (*.exe)", "Applications (*.exe)", "アプリ (*.exe)");
#else
    // 手动关联和重新定位无需识别程序格式，Unix 可执行文件往往没有扩展名。
    return QString();
#endif
}
