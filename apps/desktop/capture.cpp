#include "application/journal.hpp"
#include "async.hpp"
#include "library_window.hpp"
#include "platform/process.hpp"
#include "ui.hpp"

#include <QApplication>
#include <QBuffer>
#include <QCursor>
#include <QImage>
#include <QMessageBox>
#include <QScopeGuard>
#include <QToolTip>

#include <windows.h>

namespace
{
using namespace atri;

Result<Journal::Json> Capture(const std::filesystem::path& file, HWND window, bool spoiler)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    auto programs = Playtime(file).Programs();
    if (const auto* error = std::get_if<Error>(&programs))
    {
        return *error;
    }
    const auto& targets = std::get<Targets>(programs);
    const auto running = RunningPrograms(targets);
    if (const auto* error = std::get_if<Error>(&running))
    {
        return *error;
    }
    const auto& groups = std::get<ProcessGroups>(running);
    const auto prefix = std::to_string(pid) + ":";
    for (const auto& target : targets)
    {
        if (!groups.contains(target.edition_id))
        {
            continue;
        }
        const auto& candidates = groups.at(target.edition_id);
        const auto process = candidates.lower_bound(prefix);
        if (process == candidates.end() || !process->starts_with(prefix))
        {
            continue;
        }
        RECT rect;
        if (!GetClientRect(window, &rect) || rect.right <= 0 || rect.bottom <= 0 ||
            static_cast<qint64>(rect.right) * rect.bottom > 32000000 || GetForegroundWindow() != window)
        {
            break;
        }
        const auto dc = CreateCompatibleDC(nullptr);
        if (!dc)
        {
            break;
        }
        const auto release = qScopeGuard(
            [&]
            {
                DeleteDC(dc);
            });
        auto info = BITMAPINFO();
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = rect.right;
        info.bmiHeader.biHeight = -rect.bottom;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        void* pixels = nullptr;
        const auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!bitmap)
        {
            break;
        }
        const auto previous = SelectObject(dc, bitmap);
        const auto reset = qScopeGuard(
            [&]
            {
                SelectObject(dc, previous);
                DeleteObject(bitmap);
            });
        // 不截桌面再裁剪。原窗口不允许捕获或已切换进程时不落盘。
        if (!previous || !PrintWindow(window, dc, PW_CLIENTONLY | PW_RENDERFULLCONTENT))
        {
            break;
        }
        GdiFlush();
        DWORD after = 0;
        GetWindowThreadProcessId(window, &after);
        const auto current = RunningPrograms(targets);
        const auto* active = std::get_if<ProcessGroups>(&current);
        if (pid != after || GetForegroundWindow() != window || !active ||
            !active->contains(target.edition_id) || !active->at(target.edition_id).contains(*process))
        {
            break;
        }
        QImage image(static_cast<uchar*>(pixels), rect.right, rect.bottom, QImage::Format_RGB32);
        QBuffer buffer;
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
        {
            break;
        }
        return Journal(file).Capture(target.game_id, buffer.data().toStdString(), spoiler);
    }
    return Error(5, "CAPTURE_UNAVAILABLE", "请将已登记的游戏置于前台");
}
} // namespace

LibraryWindow::~LibraryWindow()
{
    if (hotkey_)
    {
        UnregisterHotKey(reinterpret_cast<HWND>(winId()), 9);
    }
}

void LibraryWindow::RegisterCapture()
{
    const auto enabled = settings_.value("capture", false).toBool();
    if (enabled == hotkey_)
    {
        return;
    }
    const auto handle = reinterpret_cast<HWND>(winId());
    if (!enabled)
    {
        UnregisterHotKey(handle, 9);
        hotkey_ = false;
        return;
    }
    hotkey_ = RegisterHotKey(handle, 9, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F9) != 0;
    if (!hotkey_)
    {
        QMessageBox::warning(
            this, "AtriBox",
            Ui("截图快捷键已被占用", "Capture shortcut unavailable", "撮影キーを登録できません"));
    }
}

bool LibraryWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result)
{
    const auto* event = static_cast<MSG*>(message);
    if (hotkey_ && event->message == WM_HOTKEY && event->wParam == 9)
    {
        CaptureWindow();
        *result = 0;
        return true;
    }
    return QWidget::nativeEvent(type, message, result);
}

void LibraryWindow::CaptureWindow()
{
    if (capturing_)
    {
        return;
    }
    capturing_ = true;
    RunAsync(
        *this,
        [file = library_.File(), window = GetForegroundWindow(),
         spoiler = settings_.value("spoiler", false).toBool()]
        {
            return Capture(file, window, spoiler);
        },
        [this](const auto& result)
        {
            capturing_ = false;
            const auto saved = std::holds_alternative<Journal::Json>(result);
            QToolTip::showText(QCursor::pos(), saved ? Ui("截图已保存", "Screenshot saved", "保存しました")
                                                     : Ui("未能截取游戏窗口", "Game window unavailable",
                                                          "撮影できませんでした"));
            if (saved && !QApplication::activeModalWidget())
            {
                Refresh();
            }
        });
}
