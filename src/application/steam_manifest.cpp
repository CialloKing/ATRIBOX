#include "application/steam_manifest.hpp"

#include "application/automation_internal.hpp"
#include "application/metadata.hpp"
#include "application/store.hpp"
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

// 同名键会出现在不同层级，调用方按完整作用域取值。
template <class Visit> bool Read(const fs::path& file, Visit visit, std::uintmax_t limit = 4 * 1024 * 1024)
{
    if (Redirected(file) || !fs::is_regular_file(file))
    {
        return false;
    }
    const auto size = fs::file_size(file);
    if (!size || size > limit)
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

fs::path GameFolder(fs::path program)
{
    while (program.has_relative_path())
    {
        program = program.parent_path();
        const auto common = program.parent_path();
        if (FoldAscii(Utf8(common.filename())) == "common" &&
            FoldAscii(Utf8(common.parent_path().filename())) == "steamapps")
        {
            return program;
        }
    }
    return {};
}

void CheckInstalled(const fs::path& program, const std::string& id)
{
    if (id.empty())
    {
        return;
    }
    if (!ValidExternalId("steam", id))
    {
        throw Error(2, "INVALID_STEAM_APP", "无效的 Steam AppID");
    }
    const auto unavailable =
        Error(3, "STEAM_APP_UNAVAILABLE",
              "未找到有效的 Steam 安装。请在客户端安装或验证游戏文件，移动后请重新定位程序");
    if (!fs::is_regular_file(program))
    {
        throw unavailable;
    }
    // 兼容手动登记的库外程序。标准安装必须仍由相同 AppID 的清单指向。
    const auto folder = GameFolder(program);
    if (folder.empty())
    {
        return;
    }
    const auto apps = folder.parent_path().parent_path();
    CheckPath(program);
    const auto app = ReadApp(apps / ("appmanifest_" + id + ".acf"));
    if (!app)
    {
        throw unavailable;
    }
    if (fs::canonical(app->folder) != fs::canonical(folder))
    {
        throw Error(7, "STEAM_APP_MISMATCH", "Steam 清单指向其他目录，请重新扫描并核对 AppID 和安装位置");
    }
}

namespace
{
template <class T> T Number(const std::string& text)
{
    T value = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    return result.ec == std::errc() && result.ptr == end ? value : 0;
}

fs::path Client(const fs::path& library, std::uint32_t& active)
{
#ifdef _WIN32
    // 扩展库只有游戏文件。先核对客户端登记的库，避免把其他 Steam 安装的账号套到当前游戏。
    wchar_t path[32768];
    DWORD size = sizeof(path);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, path,
                     &size) == ERROR_SUCCESS)
    {
        const fs::path client(path);
        if (LocalFolder(client))
        {
            bool match = fs::equivalent(client, library);
            if (!match && !fs::is_directory(library / "userdata") && !Redirected(client / "steamapps"))
            {
                const auto key = storage::PathKey(library);
                for (const auto& name : LibraryFolders(client / "steamapps"))
                {
                    if (!name.empty() && storage::PathKey(FromUtf8(name).lexically_normal()) == key)
                    {
                        match = true;
                        break;
                    }
                }
            }
            if (match)
            {
                size = sizeof(active);
                RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser",
                             RRF_RT_REG_DWORD | RRF_ZEROONFAILURE, nullptr, &active, &size);
                return client;
            }
        }
    }
#else
    (void)active;
#endif
    return library;
}

std::uint32_t Account(const fs::path& client)
{
    const auto logins = client / "config" / "loginusers.vdf";
    CheckPath(logins);
    std::uint32_t selected = 0;
    if (fs::exists(logins))
    {
        const auto valid =
            Read(logins,
                 [&](const auto& scope, const auto& key, const auto& value)
                 {
                     if (scope.size() == 2 && scope[0] == "users" && key == "mostrecent" && value == "1")
                     {
                         // loginusers 用 SteamID64，userdata 目录名只取个人账号的低 32 位。
                         const auto id = Number<std::uint64_t>(scope[1]);
                         if (selected || (id >> 32) != 0x01100001 || !std::uint32_t(id))
                         {
                             return false;
                         }
                         selected = static_cast<std::uint32_t>(id);
                     }
                     return true;
                 });
        if (!valid || selected)
        {
            return valid ? selected : 0;
        }
    }
    // 无最近登录标记时只接受唯一账号，不能猜测或合并同一台电脑上多人的时长。
    const auto users = client / "userdata";
    CheckPath(users);
    for (const auto& item : fs::directory_iterator(users))
    {
        const auto account = Number<std::uint32_t>(Utf8(item.path().filename()));
        if (account && !Redirected(item.path()) && item.is_directory())
        {
            if (selected)
            {
                return 0;
            }
            selected = account;
        }
    }
    return selected;
}

std::int64_t Seconds(const fs::path& config, const std::string& app)
{
    CheckPath(config);
    if (!fs::is_regular_file(config))
    {
        return 0;
    }
    // 批量导入时每个线程只缓存最近一份配置里的 AppID 和时长，不保留其他账号资料。
    struct Cache
    {
        fs::path path;
        fs::file_time_type time;
        std::uintmax_t size = 0;
        std::map<std::string, std::int64_t> seconds;
    };
    thread_local Cache cache;
    const auto time = fs::last_write_time(config);
    const auto size = fs::file_size(config);
    if (cache.path != config || cache.time != time || cache.size != size)
    {
        Cache next(config, time, size, {});
        const auto valid = Read(
            config,
            [&](const auto& scope, const auto& key, const auto& value)
            {
                if (key == "playtime" && scope.size() == 6 && scope[0] == "userlocalconfigstore" &&
                    scope[1] == "software" && scope[2] == "valve" && scope[3] == "steam" &&
                    scope[4] == "apps" && ValidExternalId("steam", scope[5]))
                {
                    const auto minutes = Number<std::uint32_t>(value);
                    auto [entry, inserted] = next.seconds.emplace(scope[5], minutes * 60LL);
                    if (!inserted)
                    {
                        entry->second = 0;
                    }
                }
                return true;
            },
            32 * 1024 * 1024);
        if (!valid)
        {
            return 0;
        }
        cache = std::move(next);
    }
    const auto found = cache.seconds.find(app);
    return found == cache.seconds.end() ? 0 : found->second;
}

std::string MatchApp(const fs::path& folder)
{
    // 手选程序时只匹配明确指向这个安装目录的清单，不改变原本的直接启动方式。
    std::string id;
    for (const auto& file : fs::directory_iterator(folder.parent_path().parent_path()))
    {
        const auto name = FoldAscii(Utf8(file.path().filename()));
        if (!name.starts_with("appmanifest_") || !name.ends_with(".acf"))
        {
            continue;
        }
        try
        {
            const auto app = ReadApp(file.path());
            if (app && fs::equivalent(app->folder, folder))
            {
                if (!id.empty())
                {
                    return {};
                }
                id = app->id;
            }
        }
        catch (const Error&)
        {
            // 忽略库内其他损坏的清单，与 Steam 扫描一致。
        }
        catch (const fs::filesystem_error&)
        {
        }
    }
    return id;
}
} // namespace

bool IsInstalledProgram(const fs::path& program)
{
    if (program.empty() || automation::Delegated())
    {
        return false;
    }
    try
    {
        const auto folder = GameFolder(program);
        return !folder.empty() && LocalFolder(folder) && !MatchApp(folder).empty();
    }
    catch (const Error&)
    {
        return false;
    }
    catch (const fs::filesystem_error&)
    {
        return false;
    }
}

std::optional<Played> ReadPlaytime(const fs::path& program, const std::string& id)
{
    // 助手的游戏目录授权不包含客户端账号配置。
    if (program.empty() || automation::Delegated())
    {
        return std::nullopt;
    }
    try
    {
        const auto folder = GameFolder(program);
        if (folder.empty() || !LocalFolder(folder))
        {
            return std::nullopt;
        }
        const auto app = id.empty() ? MatchApp(folder) : id;
        if (app.empty())
        {
            return std::nullopt;
        }
        std::uint32_t user = 0;
        const auto client = Client(folder.parent_path().parent_path().parent_path(), user);
        if (!user)
        {
            user = Account(client);
        }
        if (user)
        {
            const auto config = client / "userdata" / std::to_string(user) / "config" / "localconfig.vdf";
            if (const auto seconds = Seconds(config, app))
            {
                return Played{app, seconds};
            }
        }
    }
    catch (const Error&)
    {
        // 时长是可选的本机缓存，无法读取时仍允许登记游戏。
    }
    catch (const fs::filesystem_error&)
    {
    }
    return std::nullopt;
}
} // namespace atri::steam
