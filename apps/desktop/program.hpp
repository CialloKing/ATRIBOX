#pragma once

#include "ui.hpp"
#include <QDir>
#include <QFileInfo>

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

inline QString ScanFilter()
{
    return QString(Ui("启动程序 (%1)", "Programs (%1)", "プログラム (%1)")).arg(ScanPatterns);
}

inline QString ScanHint()
{
    return QString(Ui("选择或拖入游戏文件夹或程序（%1）来识别标题和版本。",
                      "Choose or drop a game folder or program (%1) to detect the title and edition.",
                      "ゲームフォルダーまたはプログラム（%1）を選択するかドロップしてください。"))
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
