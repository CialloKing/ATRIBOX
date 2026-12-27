#include "platform/file_monitor.hpp"

#include "application/save_evidence.hpp"
#include "core/path.hpp"

#include <evntcons.h>
#include <evntrace.h>
#include <tdh.h>

#include <algorithm>
#include <bit>
#include <thread>

namespace atri::win
{
namespace
{
// Microsoft-Windows-Kernel-File 的 Create、Write 和 RenamePath。仅打开文件不算写入。
constexpr GUID kernelFile = {0xedd08927, 0x9cc4, 0x4e65, {0xb9, 0x70, 0xc2, 0x56, 0x0f, 0xb5, 0xc2, 0x89}};
constexpr ULONGLONG keywords = 0x80 | 0x200 | 0x800;
constexpr USHORT opened = 12, written = 16, renamed = 27;

struct Session
{
    EVENT_TRACE_PROPERTIES properties{};
    wchar_t logger[128]{};
    TRACEHANDLE handle = 0;
    TRACEHANDLE reader = INVALID_PROCESSTRACE_HANDLE;

    void Start(const wchar_t* name)
    {
        properties.Wnode.BufferSize = sizeof(properties) + sizeof(logger);
        properties.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        properties.Wnode.ClientContext = 1;
        properties.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        properties.FlushTimer = 1;
        properties.LoggerNameOffset = sizeof(properties);
        const auto status = StartTraceW(&handle, name, &properties);
        if (status != ERROR_SUCCESS)
        {
            handle = 0;
            if (status == ERROR_ACCESS_DENIED)
            {
                throw Error(5, "FILE_TRACE_DENIED",
                            "Windows 拒绝了实时跟踪权限。可改用目录监听，或在有跟踪权限时重试。");
            }
            throw Error(9, "FILE_TRACE_UNAVAILABLE",
                        "无法创建 Windows 实时跟踪会话，请检查是否已有监控在运行。");
        }
    }

    bool Stop()
    {
        if (handle && ControlTraceW(handle, nullptr, &properties, EVENT_TRACE_CONTROL_STOP) != ERROR_SUCCESS)
        {
            return false;
        }
        handle = 0;
        return true;
    }

    void Close()
    {
        if (reader != INVALID_PROCESSTRACE_HANDLE)
        {
            CloseTrace(reader);
            reader = INVALID_PROCESSTRACE_HANDLE;
        }
    }

    ~Session()
    {
        Stop();
        Close();
    }
};

std::wstring Field(EVENT_RECORD* event, const wchar_t* name)
{
    PROPERTY_DATA_DESCRIPTOR descriptor{};
    descriptor.PropertyName = reinterpret_cast<ULONGLONG>(name);
    descriptor.ArrayIndex = ULONG_MAX;
    ULONG bytes = 0;
    if (TdhGetPropertySize(event, 0, nullptr, 1, &descriptor, &bytes) != ERROR_SUCCESS || !bytes ||
        bytes % sizeof(wchar_t) || bytes > 65536)
    {
        return {};
    }
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (TdhGetProperty(event, 0, nullptr, 1, &descriptor, bytes, reinterpret_cast<PBYTE>(value.data())) !=
        ERROR_SUCCESS)
    {
        return {};
    }
    if (value.back() == 0)
    {
        value.pop_back();
    }
    return value;
}

struct FileEvents
{
    FileActivity& activity;
    std::map<std::wstring, std::wstring> drives;
    std::map<std::pair<DWORD, ULONGLONG>, std::wstring> names;

    explicit FileEvents(FileActivity& current) : activity(current)
    {
        for (wchar_t letter = L'A'; letter <= L'Z'; ++letter)
        {
            const auto drive = std::wstring(1, letter) + L":";
            const auto type = GetDriveTypeW((drive + L"\\").c_str());
            wchar_t device[1024];
            if ((type == DRIVE_FIXED || type == DRIVE_REMOVABLE) &&
                QueryDosDeviceW(drive.c_str(), device, 1024))
            {
                drives.emplace(device, drive);
            }
        }
    }

    std::wstring LocalPath(std::wstring name) const
    {
        if (name.starts_with(L"\\??\\"))
        {
            name.erase(0, 4);
        }
        for (const auto& [device, drive] : drives)
        {
            if (name.starts_with(device + L"\\"))
            {
                return drive + name.substr(device.size());
            }
            if (name.starts_with(drive + L"\\"))
            {
                return name;
            }
        }
        return {};
    }

    void Accept(EVENT_RECORD* event)
    {
        const auto& header = event->EventHeader;
        const auto id = header.EventDescriptor.Id;
        if (header.ProviderId != kernelFile || (id != opened && id != written && id != renamed))
        {
            return;
        }
        // 内核提供程序不能用用户态 PID 过滤器。先检查发起进程，再解析任何路径。
        const auto game = activity.processes.find(header.ProcessId);
        if (game == activity.processes.end())
        {
            return;
        }
        if (WaitForSingleObject(game->second.get(), 0) != WAIT_TIMEOUT)
        {
            // 退出后缓冲区仍有事件，用原句柄的退出时刻排除复用 PID 的新程序。
            FILETIME created, exited, kernel, user;
            const auto time = std::bit_cast<FILETIME>(header.TimeStamp);
            if (!GetProcessTimes(game->second.get(), &created, &exited, &kernel, &user) ||
                CompareFileTime(&time, &exited) > 0)
            {
                return;
            }
        }
        PROPERTY_DATA_DESCRIPTOR descriptor{};
        descriptor.PropertyName = reinterpret_cast<ULONGLONG>(L"FileObject");
        descriptor.ArrayIndex = ULONG_MAX;
        ULONGLONG object = 0;
        if (TdhGetProperty(event, 0, nullptr, 1, &descriptor, sizeof(object),
                           reinterpret_cast<PBYTE>(&object)) != ERROR_SUCCESS ||
            !object)
        {
            activity.incomplete = true;
            return;
        }
        const auto key = std::make_pair(header.ProcessId, object);
        if (id == opened || id == renamed)
        {
            // FileObject 会复用。即使本次打开的设备无法解析，也必须丢弃旧映射。
            names.erase(key);
            auto path = LocalPath(Field(event, id == opened ? L"FileName" : L"FilePath"));
            if (path.empty())
            {
                return;
            }
            if (names.size() >= 16384)
            {
                names.clear();
                activity.incomplete = true;
            }
            names.emplace(key, std::move(path));
        }
        if (id != opened)
        {
            const auto found = names.find(key);
            if (found != names.end())
            {
                activity.Record(found->second);
            }
        }
    }
};

void WINAPI Consume(EVENT_RECORD* record) noexcept
{
    auto& events = *static_cast<FileEvents*>(record->UserContext);
    try
    {
        events.Accept(record);
    }
    catch (...)
    {
        // 异常不能穿过系统回调边界。
        events.activity.incomplete = true;
    }
}
} // namespace

bool FileActivity::Active()
{
    if (GetTickCount64() >= deadline)
    {
        incomplete = true;
        return false;
    }
    // 桌面发出停止信号或异常退出时，辅助程序也必须关闭跟踪会话。
    DWORD pending = 0;
    if (control && (!PeekNamedPipe(control, nullptr, 0, nullptr, &pending, nullptr) || pending))
    {
        return false;
    }
    return !stop.stop_requested() &&
           std::ranges::any_of(processes,
                               [](const auto& process)
                               {
                                   return WaitForSingleObject(process.second.get(), 0) == WAIT_TIMEOUT;
                               });
}

void FileActivity::Record(const std::filesystem::path& path)
{
    for (const auto& part : path.parent_path())
    {
        if (save::GraphicsCache(FoldAscii(Utf8(part))))
        {
            return;
        }
    }
    if (paths.size() < 4096)
    {
        paths.insert(path);
    }
    else
    {
        incomplete = true;
    }
}

void TraceWrites(FileActivity& activity)
{
    FileEvents events(activity);
    Session session;
    wchar_t name[] = L"ATRIBOX.SaveMonitor";
    session.Start(name);
    EVENT_TRACE_LOGFILEW stream{};
    stream.LoggerName = name;
    stream.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    stream.EventRecordCallback = Consume;
    stream.Context = &events;
    session.reader = OpenTraceW(&stream);
    const auto status = session.reader == INVALID_PROCESSTRACE_HANDLE
                            ? GetLastError()
                            : EnableTraceEx2(session.handle, &kernelFile, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                                             TRACE_LEVEL_VERBOSE, keywords, 0, 5000, nullptr);
    if (status == ERROR_ACCESS_DENIED)
    {
        throw Error(5, "FILE_TRACE_DENIED",
                    "Windows 拒绝了实时跟踪权限。可改用目录监听，或在有跟踪权限时重试。");
    }
    if (status != ERROR_SUCCESS || session.reader == INVALID_PROCESSTRACE_HANDLE)
    {
        throw Error(5, "FILE_TRACE_UNAVAILABLE", "无法启用 Windows 文件事件，请改用目录监听");
    }
    // 先停止会话，让 ProcessTrace 处理完退出时的最后一批存档写入，再释放读取句柄。
    auto reader = session.reader;
    std::jthread controller(
        [&](std::stop_token stop)
        {
            while (!stop.stop_requested() && activity.Active())
            {
                Sleep(100);
            }
            if (!session.Stop())
            {
                activity.incomplete = true;
                session.Close();
            }
        });
    activity.ready();
    const auto result = ProcessTrace(&reader, 1, nullptr, nullptr);
    controller.request_stop();
    controller.join();
    if (result != ERROR_SUCCESS || session.properties.EventsLost || session.properties.RealTimeBuffersLost ||
        stream.EventsLost || activity.Active())
    {
        activity.incomplete = true;
    }
}
} // namespace atri::win
