#include "login.hpp"

#include "application/profile.hpp"
#include "ui.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <memory>

#include <shlobj.h>
#include <windows.h>
#include <wrl/client.h>

namespace
{
QString LinkPath(const KNOWNFOLDERID& id, const QString& name)
{
    PWSTR raw = nullptr;
    const auto result = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(raw, CoTaskMemFree);
    if (FAILED(result))
    {
        return QString();
    }
    return QDir(QString::fromWCharArray(raw)).filePath(name + ".lnk");
}

enum class Link
{
    Missing,
    Matching,
    Stale,
    Other
};

bool Missing(DWORD error)
{
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

// 只读快捷方式本身，不解析重定向、不执行目标或参数。
Link Shortcut(const QString& path, const QString& arguments, bool create = false)
{
    const auto name = QDir::toNativeSeparators(path).toStdWString();
    if (!create)
    {
        // QFile::exists 会跟随 .lnk，无法区分文件不存在和目标程序已移动。
        const auto attributes = GetFileAttributesW(name.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            return Missing(GetLastError()) ? Link::Missing : Link::Other;
        }
        if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
        {
            return Link::Other;
        }
    }
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto apartment = qScopeGuard(
        [initialized]
        {
            if (SUCCEEDED(initialized))
            {
                CoUninitialize();
            }
        });
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)))
    {
        return Link::Other;
    }
    const auto executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    if (create)
    {
        if (FAILED(link->SetPath(executable.toStdWString().c_str())) ||
            FAILED(link->SetArguments(arguments.toStdWString().c_str())) ||
            FAILED(file->Save(name.c_str(), true)))
        {
            return Link::Other;
        }
        return Link::Matching;
    }
    std::wstring target(32768, L'\0'), options(32768, L'\0');
    if (FAILED(file->Load(name.c_str(), STGM_READ)) ||
        link->GetPath(target.data(), static_cast<int>(target.size()), nullptr, SLGP_RAWPATH) != S_OK ||
        FAILED(link->GetArguments(options.data(), static_cast<int>(options.size()))) ||
        arguments != QString::fromWCharArray(options.c_str()))
    {
        return Link::Other;
    }
    const auto previous = QString::fromWCharArray(target.c_str());
    if (executable.compare(previous, Qt::CaseInsensitive) == 0)
    {
        return Link::Matching;
    }
    // 仅允许修复本地失效的同名程序，不能覆盖其他安装或暂时不可达的网络路径。
    if (previous.size() > 3 && previous.mid(1, 2) == ":\\" &&
        QFileInfo(previous).fileName().compare(QFileInfo(executable).fileName(), Qt::CaseInsensitive) == 0 &&
        GetDriveTypeW(previous.left(3).toStdWString().c_str()) == DRIVE_FIXED &&
        GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES && Missing(GetLastError()))
    {
        return Link::Stale;
    }
    return Link::Other;
}

bool WriteShortcut(const QString& path, const QString& arguments, bool repair = false)
{
    QTemporaryDir temp(QFileInfo(path).absoluteDir().filePath(".atribox-XXXXXX"));
    const auto staged = temp.filePath("ATRIBOX.lnk");
    if (!temp.isValid() || Shortcut(staged, arguments, true) != Link::Matching ||
        Shortcut(staged, arguments) != Link::Matching || (repair && Shortcut(path, arguments) != Link::Stale))
    {
        return false;
    }
    return MoveFileExW(QDir::toNativeSeparators(staged).toStdWString().c_str(),
                       QDir::toNativeSeparators(path).toStdWString().c_str(),
                       repair ? MOVEFILE_REPLACE_EXISTING : 0);
}

bool Disabled(HKEY root, const QString& path)
{
    // Explorer 的状态格式未公开。只识别已知禁用值，不写回或重置系统选择。
    constexpr auto key =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\StartupFolder";
    BYTE value[64] = {};
    DWORD size = sizeof(value);
    return RegGetValueW(root, key, QFileInfo(path).fileName().toStdWString().c_str(), RRF_RT_REG_BINARY,
                        nullptr, value, &size) == ERROR_SUCCESS &&
           size >= sizeof(DWORD) && (value[0] == 3 || value[0] == 7);
}
} // namespace

bool CreateGameShortcut(const QString& path, const QString& directory, const QString& id)
{
    // 快捷方式只保存档案和作品身份，打开时重新检查可见性，不保存程序路径或启动参数。
    const auto uuid = QUuid::fromString(id);
    if (uuid.isNull() || !path.endsWith(".lnk", Qt::CaseInsensitive) || QFile::exists(path))
    {
        return false;
    }
    const auto args =
        "--data-dir \"" + QDir(directory).absolutePath() + "\" --game " + uuid.toString(QUuid::WithoutBraces);
    return WriteShortcut(path, args);
}

bool StartsAtLogin(LoginState state)
{
    return state == LoginState::On || state == LoginState::AllUsers || state == LoginState::Duplicate;
}

LoginShortcut LoginShortcut::ForProfile(const QString& directory, LoginTarget target)
{
    LoginShortcut shortcut;
    QString name = "ATRIBOX";
    const auto standard = atri::DataDirectory(std::nullopt);
    const auto* folder = std::get_if<std::filesystem::path>(&standard);
    if (!folder || QDir(directory) != QDir(PathText(*folder)))
    {
        // 自定义档案要在下次登录时打开同一目录，不能依赖启动时的工作目录。
        shortcut.arguments = "--data-dir \"" + QDir(directory).absolutePath() + "\"";
    }
    if (target == LoginTarget::Monitor)
    {
        name += " Monitor";
        if (!shortcut.arguments.isEmpty())
        {
            // 不同档案可独立常驻，启动项名称不暴露自定义目录。
            const auto hash = QCryptographicHash::hash(shortcut.arguments.toCaseFolded().toUtf8(),
                                                       QCryptographicHash::Sha256);
            name += " " + QString::fromLatin1(hash.toHex().left(12));
            shortcut.arguments += " ";
        }
        shortcut.arguments += "--monitor-only";
    }
    shortcut.user = LinkPath(FOLDERID_Startup, name);
    shortcut.common = LinkPath(FOLDERID_CommonStartup, name);
    return shortcut;
}

LoginState LoginShortcut::State() const
{
    if (user.isEmpty() || common.isEmpty())
    {
        return LoginState::Unavailable;
    }
    const auto local = Shortcut(user, arguments);
    const auto shared = Shortcut(common, arguments);
    const bool known = local == Link::Matching || local == Link::Stale || shared == Link::Matching;
    if ((known && Disabled(HKEY_CURRENT_USER, user)) ||
        (shared == Link::Matching && Disabled(HKEY_LOCAL_MACHINE, common)))
    {
        return LoginState::Disabled;
    }
    if (shared == Link::Matching)
    {
        return local == Link::Matching ? LoginState::Duplicate : LoginState::AllUsers;
    }
    if (local == Link::Matching)
    {
        return LoginState::On;
    }
    if (shared != Link::Missing || local == Link::Other)
    {
        return LoginState::Unavailable;
    }
    return local == Link::Stale ? LoginState::Repairable : LoginState::Off;
}

bool LoginShortcut::SetEnabled(bool enabled) const
{
    const auto state = State();
    if (!enabled)
    {
        // 不删除其他安装或其他档案的同名文件，也不修改整机安装器管理的快捷方式。
        if (state != LoginState::On)
        {
            return state == LoginState::Off;
        }
        // 整机同名项可属于其他档案，移除个人项后仍应核对本档案的实际状态。
        return QFile::remove(user) && Shortcut(user, arguments) == Link::Missing &&
               Shortcut(common, arguments) != Link::Matching;
    }
    if (state != LoginState::Off && state != LoginState::Repairable)
    {
        return StartsAtLogin(state);
    }
    return QDir().mkpath(QFileInfo(user).absolutePath()) &&
           WriteShortcut(user, arguments, state == LoginState::Repairable) && State() == LoginState::On;
}

bool LoginShortcut::RemoveDuplicate() const
{
    return State() == LoginState::Duplicate && QFile::remove(user) && State() == LoginState::AllUsers;
}

atri::Result<atri::WorkerStatus> ChangeMonitoring(const std::filesystem::path& file,
                                                  const LoginShortcut& shortcut, atri::WorkerAction action)
{
    using namespace atri;
    if (action != WorkerAction::Start && action != WorkerAction::Stop && action != WorkerAction::UntilIdle)
    {
        return ControlWorker(file, action);
    }
    const auto state = shortcut.State();
    const bool start = action == WorkerAction::Start;
    const bool change = start ? !StartsAtLogin(state) : state == LoginState::On;
    // 同步、扫描和临时计时也会启动后台。只有用户主动开启持续监听才登记登录恢复。
    if (change && !shortcut.SetEnabled(start))
    {
        return Error(9, "MONITOR_STARTUP_FAILED", "持续监听设置失败，请检查 Windows 启动应用和启动文件夹");
    }
    auto result = ControlWorker(file, action);
    if (change && std::holds_alternative<Error>(result) && !shortcut.SetEnabled(!start))
    {
        return Error(9, "MONITOR_STARTUP_FAILED", "后台操作失败，无法还原持续监听启动项，请检查启动文件夹");
    }
    return result;
}
