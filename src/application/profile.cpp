#include "application/profile.hpp"

#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#endif

namespace atri
{
namespace fs = std::filesystem;

Result<fs::path> DataDirectory(const std::optional<fs::path>& requested)
{
    // 显式空路径不能让操作意外落到用户的默认档案。
    if (requested)
    {
        if (requested->empty())
        {
            return Error(2, "INVALID_DATA_DIR", "数据目录不能为空");
        }
        return *requested;
    }
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size == 0 || size >= buffer.size())
    {
        return Error(9, "NO_DATA_DIR", "无法确定程序目录，请指定 --data-dir");
    }
    const auto folder = fs::path(buffer.substr(0, size)).parent_path();
    try
    {
        if (fs::is_regular_file(folder / "portable.flag"))
        {
            return folder / "userdata";
        }
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "FILE_ACCESS_FAILED", "无法检查便携模式标志");
    }
    size = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    if (size > 0 && size < buffer.size())
    {
        return fs::path(buffer.substr(0, size)) / "AtriBox" / "data";
    }
#else
    if (const auto* data = std::getenv("XDG_DATA_HOME"); data && fs::path(data).is_absolute())
    {
        return fs::path(data) / "atribox";
    }
    if (const auto* home = std::getenv("HOME"); home && fs::path(home).is_absolute())
    {
        return fs::path(home) / ".local" / "share" / "atribox";
    }
#endif
    return Error(9, "NO_DATA_DIR", "无法确定数据目录，请指定 --data-dir");
}
} // namespace atri
