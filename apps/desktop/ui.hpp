#pragma once
#include "core/path.hpp"
#include <QString>

namespace atri
{
struct Error;
}

void SetUiLanguage(int language);
QString ErrorText(const atri::Error& error);

inline constexpr char brandName[] = "ATRIBOX";

// POSIX 的宽字符路径转换会受区域设置影响。桌面和 CLI 共用 UTF-8 路径边界。
inline std::filesystem::path FilePath(const QString& value)
{
    return atri::FromUtf8(value.toStdString());
}

inline QString PathText(const std::filesystem::path& path)
{
    return QString::fromStdString(atri::Utf8(path));
}

// 桌面进程一次打开一个档案。机器字段与第三方资料不经过界面翻译。
inline int uiLanguage = 0;
inline const char* Ui(const char* chinese, const char* english, const char* japanese)
{
    return uiLanguage == 1 ? english : uiLanguage == 2 ? japanese : chinese;
}

class QWidget;
class QIcon;
enum class Glyph
{
    Back,
    Up,
    Down,
    Chevron,
    Search,
    Info,
    More,
    Plus,
    Play,
    Star,
    Saved
};
QIcon Symbol(Glyph glyph, bool primary = false);
void Notify(QWidget& window, const QString& message);
