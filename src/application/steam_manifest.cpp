#include "application/steam_manifest.hpp"

#include "application/metadata.hpp"
#include "core/content.hpp"
#include "core/path.hpp"

#include <charconv>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace atri::steam
{
namespace
{
namespace fs = std::filesystem;

// 只取 AppState 自身的字段或编号库下的 path，避免把嵌套的配置项当成安装信息。
template <class Visit> bool Read(const fs::path& file, Visit visit)
{
    if (Redirected(file) || !fs::is_regular_file(file))
    {
        return false;
    }
    const auto size = fs::file_size(file);
    if (!size || size > 4 * 1024 * 1024)
    {
        return false;
    }
    std::string data(static_cast<std::size_t>(size), '\0');
    std::ifstream input(file, std::ios::binary);
    if (!input.read(data.data(), static_cast<std::streamsize>(size)) || data.find('\0') != data.npos)
    {
        return false;
    }
#ifdef _WIN32
    // 丢弃损坏的路径，避免把无效字节转换成替代字符后进入另一个目录。
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(), static_cast<int>(size), nullptr, 0))
    {
        return false;
    }
#endif
    if (data.starts_with("\xef\xbb\xbf"))
    {
        data.erase(0, 3);
    }
    std::istringstream stream(std::move(data));
    std::vector<std::string> scope;
    while (stream >> std::ws && !stream.eof())
    {
        if (stream.peek() == '/')
        {
            std::string comment;
            std::getline(stream, comment);
            continue;
        }
        if (stream.peek() == '}')
        {
            if (scope.empty())
            {
                return false;
            }
            stream.get();
            scope.pop_back();
            continue;
        }
        std::string key, value;
        if (!(stream >> std::quoted(key) >> std::ws) || scope.size() > 32)
        {
            return false;
        }
        key = FoldAscii(std::move(key));
        if (stream.peek() == '{')
        {
            stream.get();
            scope.push_back(std::move(key));
        }
        else if (!(stream >> std::quoted(value)) || !visit(scope, key, value))
        {
            return false;
        }
    }
    return scope.empty();
}

bool Installed(const std::string& value)
{
    unsigned flags = 0;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, flags);
    // 已装好并等待更新仍可启动，卸载中或缺少文件的残留目录不能作为安装依据。
    constexpr unsigned fullyInstalled = 4, unavailable = 1 | 32 | 128 | 2048;
    return result.ec == std::errc() && result.ptr == end && (flags & fullyInstalled) &&
           !(flags & unavailable);
}
} // namespace

std::optional<App> ReadApp(const fs::path& manifest)
{
    std::map<std::string, std::string> fields;
    const auto ok =
        Read(manifest,
             [&](const auto& scope, const auto& key, const auto& value)
             {
                 if ((scope.empty() || (scope.size() == 1 && scope.front() == "appstate")) &&
                     (key == "appid" || key == "name" || key == "installdir" || key == "stateflags"))
                 {
                     return fields.emplace(key, value).second;
                 }
                 return true;
             });
    const auto& id = fields["appid"];
    if (!ok || !ValidExternalId("steam", id) ||
        FoldAscii(Utf8(manifest.filename())) != "appmanifest_" + id + ".acf" ||
        (fields.contains("stateflags") && !Installed(fields.at("stateflags"))))
    {
        return std::nullopt;
    }
    const auto& name = fields["installdir"];
    RequireComponent(name);
    const auto common = manifest.parent_path() / "common";
    const auto folder = common / FromUtf8(name);
    if (Redirected(common) || Redirected(folder) || !fs::is_directory(folder))
    {
        return std::nullopt;
    }
    return App{id, fields["name"], folder};
}

std::vector<std::string> LibraryFolders(const fs::path& apps)
{
    std::vector<std::string> paths;
    const auto number = [](const std::string& key)
    {
        return !key.empty() && key.find_first_not_of("0123456789") == key.npos;
    };
    const auto ok = Read(apps / "libraryfolders.vdf",
                         [&](const auto& scope, const auto& key, const auto& value)
                         {
                             // 旧版直接使用编号作为路径的键。每次扫描只展开所选库的这一层清单。
                             if ((scope.empty() && key == "path") ||
                                 (!scope.empty() && scope.front() == "libraryfolders" &&
                                  ((scope.size() == 1 && number(key)) ||
                                   (scope.size() == 2 && number(scope.back()) && key == "path"))))
                             {
                                 if (paths.size() >= 128)
                                 {
                                     return false;
                                 }
                                 paths.push_back(value);
                             }
                             return true;
                         });
    if (!ok)
    {
        paths.clear();
    }
    return paths;
}

bool LocalFolder(const fs::path& path)
{
    if (!path.is_absolute() || Utf8(path).starts_with("//"))
    {
        return false;
    }
#ifdef _WIN32
    if (path.native().starts_with(L"\\"))
    {
        return false;
    }
    const auto type = GetDriveTypeW(path.root_path().c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK)
    {
        return false;
    }
#endif
    CheckPath(path);
    return fs::is_directory(path);
}
} // namespace atri::steam
