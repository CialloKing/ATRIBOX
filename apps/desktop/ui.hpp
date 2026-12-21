#pragma once
#include <QString>

// 桌面进程一次打开一个档案。机器字段与第三方资料不经过界面翻译。
inline int uiLanguage = 0;
inline const char* Ui(const char* chinese, const char* english, const char* japanese)
{
    return uiLanguage == 1 ? english : uiLanguage == 2 ? japanese : chinese;
}
