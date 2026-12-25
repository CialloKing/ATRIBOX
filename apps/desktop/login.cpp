#include "login.hpp"

#include "application/profile.hpp"
#include "ui.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QUuid>
#include <memory>

#include <shlobj.h>
#include <windows.h>
#include <wrl/client.h>

namespace
{
QString LinkPath(const KNOWNFOLDERID& id)
{
    PWSTR raw = nullptr;
    const auto result = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(raw, CoTaskMemFree);
    if (FAILED(result))
    {
        return QString();
    }
    return QDir(QString::fromWCharArray(raw)).filePath("ATRIBOX.lnk");
}

// 只读快捷方式本身，不解析重定向、不执行目标或参数。
bool Shortcut(const QString& path, const QString& arguments, bool create)
{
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
        return false;
    }
    const auto executable = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    const auto name = QDir::toNativeSeparators(path).toStdWString();
    if (create)
    {
        return SUCCEEDED(link->SetPath(executable.toStdWString().c_str())) &&
               SUCCEEDED(link->SetArguments(arguments.toStdWString().c_str())) &&
               SUCCEEDED(file->Save(name.c_str(), true));
    }
    std::wstring target(32768, L'\0'), options(32768, L'\0');
    return SUCCEEDED(file->Load(name.c_str(), STGM_READ)) &&
           link->GetPath(target.data(), static_cast<int>(target.size()), nullptr, SLGP_RAWPATH) == S_OK &&
           SUCCEEDED(link->GetArguments(options.data(), static_cast<int>(options.size()))) &&
           executable.compare(QString::fromWCharArray(target.c_str()), Qt::CaseInsensitive) == 0 &&
           arguments == QString::fromWCharArray(options.c_str());
}
bool WriteShortcut(const QString& path, const QString& arguments)
{
    QTemporaryDir temp;
    const auto staged = temp.filePath("ATRIBOX.lnk");
    return temp.isValid() && Shortcut(staged, arguments, true) && Shortcut(staged, arguments, false) &&
           QFile::rename(staged, path);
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

LoginShortcut LoginShortcut::ForProfile(const QString& directory)
{
    LoginShortcut shortcut;
    shortcut.user = LinkPath(FOLDERID_Startup);
    shortcut.common = LinkPath(FOLDERID_CommonStartup);
    const auto standard = atri::DataDirectory(std::nullopt);
    const auto* folder = std::get_if<std::filesystem::path>(&standard);
    if (!folder || QDir(directory) != QDir(PathText(*folder)))
    {
        // 自定义档案要在下次登录时打开同一目录，不能依赖启动时的工作目录。
        shortcut.arguments = "--data-dir \"" + QDir(directory).absolutePath() + "\"";
    }
    return shortcut;
}

LoginState LoginShortcut::State() const
{
    if (user.isEmpty() || common.isEmpty())
    {
        return LoginState::Unavailable;
    }
    if (QFile::exists(user))
    {
        return Shortcut(user, arguments, false) ? LoginState::On : LoginState::Unavailable;
    }
    if (QFile::exists(common))
    {
        return Shortcut(common, arguments, false) ? LoginState::AllUsers : LoginState::Unavailable;
    }
    return LoginState::Off;
}

bool LoginShortcut::SetEnabled(bool enabled) const
{
    const auto state = State();
    if (!enabled)
    {
        // 不删除其他安装或其他档案的同名文件，也不修改整机安装器管理的快捷方式。
        return state == LoginState::Off || (state == LoginState::On && QFile::remove(user));
    }
    if (state != LoginState::Off)
    {
        return state == LoginState::On || state == LoginState::AllUsers;
    }
    return WriteShortcut(user, arguments);
}
