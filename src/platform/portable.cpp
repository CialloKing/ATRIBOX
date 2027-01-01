#include "platform/portable.hpp"

#include "core/content.hpp"

#ifdef _WIN32
#include <windows.h>
#endif

namespace atri
{
namespace fs = std::filesystem;

const Result<fs::path>& PortableRoot()
{
    // 一个进程内固定模式，不能因为启动游戏后工作目录变化或标志被移走而切换位置。
    static const auto root = []() -> Result<fs::path>
    {
#ifdef _WIN32
        std::wstring buffer(32768, L'\0');
        const auto size = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (size == 0 || size >= buffer.size())
        {
            return Error(9, "NO_DATA_DIR", "无法确定程序目录，请指定 --data-dir");
        }
        const auto folder = fs::path(buffer.substr(0, size)).parent_path();
        try
        {
            if (fs::is_regular_file(folder / "portable.flag"))
            {
                return folder;
            }
        }
        catch (const fs::filesystem_error&)
        {
            return Error(9, "FILE_ACCESS_FAILED", "无法检查便携模式标志");
        }
#endif
        return fs::path();
    }();
    return root;
}

Result<fs::path> PortableTempDirectory()
{
    const auto& root = PortableRoot();
    const auto* folder = std::get_if<fs::path>(&root);
    if (!folder || folder->empty())
    {
        return root;
    }
    try
    {
        // 临时数据可能包含存档内容，拒绝链接跳转和写入失败后的系统目录回退。
        const auto path = Below(*folder, "userdata/temp");
        fs::create_directories(path);
        return path;
    }
    catch (const Error& error)
    {
        return error;
    }
    catch (const fs::filesystem_error&)
    {
        return Error(9, "IO_ERROR", "无法创建便携临时目录 userdata/temp，请检查权限和磁盘空间");
    }
}
} // namespace atri
