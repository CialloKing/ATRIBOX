#pragma once

// 各入口与核心库一起交付。显式导出保留链接时优化，避免把第三方模板符号带入 DLL 接口。
#if defined(_WIN32)
#if defined(ATRIBOX_CORE_BUILD)
#define ATRIBOX_API __declspec(dllexport)
#else
#define ATRIBOX_API __declspec(dllimport)
#endif
#else
#define ATRIBOX_API __attribute__((visibility("default")))
#endif
