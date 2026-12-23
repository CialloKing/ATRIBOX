#include "platform/file_monitor.hpp"

#include "core/content.hpp"

#include <algorithm>
#include <array>
#include <list>

namespace atri::win
{
namespace fs = std::filesystem;
namespace
{
constexpr ULONGLONG tenMinutes = 10 * 60 * 1000;

// 每个监听的缓冲区和 OVERLAPPED 都要活到取消完成，不能随容器扩容搬迁。
class Folder
{
  public:
    explicit Folder(const fs::path& path)
        : path_(path),
          directory_(Own(CreateFileW(
              path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
              nullptr, OPEN_EXISTING,
              FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED | FILE_FLAG_OPEN_REPARSE_POINT, nullptr))),
          event_(Own(CreateEventW(nullptr, TRUE, FALSE, nullptr)))
    {
        read_.hEvent = event_.get();
        Start();
    }

    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    ~Folder()
    {
        DWORD bytes = 0;
        CancelIoEx(directory_.get(), &read_);
        GetOverlappedResult(directory_.get(), &read_, &bytes, TRUE);
    }

    void Collect(FileActivity& activity, const ChangeFilter& include, bool final)
    {
        // 第一轮完成后到下一次提交读取前的变化还在内核缓冲区，退出时也要取完。
        // 限制连续读取次数，防止繁忙目录阻塞停止或其他目录的通知。
        for (int batch = 0; batch < 8; ++batch)
        {
            if (WaitForSingleObject(event_.get(), final ? 15 : 0) != WAIT_OBJECT_0)
            {
                return;
            }
            ReadBatch(activity, include);
            Start();
        }
        if (final)
        {
            activity.incomplete = true;
        }
    }

  private:
    void ReadBatch(FileActivity& activity, const ChangeFilter& include)
    {
        DWORD bytes = 0;
        if (!GetOverlappedResult(directory_.get(), &read_, &bytes, FALSE))
        {
            throw Error(9, "MONITOR_FOLDER_FAILED", "目录监听中断，请检查目录是否可用");
        }
        if (!bytes)
        {
            activity.incomplete = true;
        }
        for (DWORD offset = 0; offset < bytes;)
        {
            const auto* entry = reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buffer_.data() + offset);
            if (entry->Action == FILE_ACTION_ADDED || entry->Action == FILE_ACTION_MODIFIED ||
                entry->Action == FILE_ACTION_RENAMED_NEW_NAME)
            {
                const fs::path relative(
                    std::wstring(entry->FileName, entry->FileNameLength / sizeof(wchar_t)));
                if (include(path_, relative))
                {
                    activity.Record(path_ / relative);
                }
            }
            if (!entry->NextEntryOffset)
            {
                break;
            }
            offset += entry->NextEntryOffset;
        }
    }

    void Start()
    {
        constexpr DWORD changes =
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE;
        if (!directory_ || !event_ ||
            !ReadDirectoryChangesW(directory_.get(), buffer_.data(), static_cast<DWORD>(buffer_.size()), TRUE,
                                   changes, nullptr, &read_, nullptr))
        {
            throw Error(9, "MONITOR_FOLDER_FAILED", "无法监听所选目录，请检查权限或取消勾选不可用的目录");
        }
    }

    fs::path path_;
    Handle directory_, event_;
    OVERLAPPED read_{};
    alignas(DWORD) std::array<BYTE, 64 * 1024> buffer_;
};
} // namespace

void FileActivity::Attach()
{
    const auto until = GetTickCount64() + tenMinutes;
    while (!stop.stop_requested() && GetTickCount64() < until)
    {
        processes = OpenGames(targets);
        if (!processes.empty())
        {
            deadline = GetTickCount64() + tenMinutes;
            return;
        }
        Sleep(200);
    }
    if (stop.stop_requested())
    {
        throw Error(6, "CANCELLED", "已取消等待游戏进程");
    }
    throw Error(9, "MONITOR_TIMEOUT", "未检测到游戏，请检查安装实例和跟踪程序");
}

bool FileActivity::Active()
{
    if (GetTickCount64() >= deadline)
    {
        incomplete = true;
        return false;
    }
    return !stop.stop_requested() &&
           std::ranges::any_of(processes,
                               [](const auto& process)
                               {
                                   return WaitForSingleObject(process.second.get(), 0) == WAIT_TIMEOUT;
                               });
}

void FileActivity::Record(const fs::path& path)
{
    if (paths.size() < 4096)
    {
        paths.insert(path);
    }
    else
    {
        incomplete = true;
    }
}

void WatchChanges(FileActivity& activity, const std::vector<fs::path>& folders, const ChangeFilter& include)
{
    activity.Attach();
    std::list<Folder> watchers;
    for (const auto& path : folders)
    {
        if (path == path.root_path() || path.native().starts_with(L"\\") ||
            GetDriveTypeW(path.root_path().c_str()) == DRIVE_REMOTE)
        {
            throw Error(11, "UNSAFE_SAVE_ROOT", "请选择本机的独立存档目录");
        }
        CheckPath(path);
        watchers.emplace_back(path);
    }
    activity.ready();
    for (;;)
    {
        Sleep(80);
        // 先检查退出，再取这一轮通知，避免丢掉进程退出前的最后一次写入。
        const bool active = activity.Active();
        for (auto& watcher : watchers)
        {
            watcher.Collect(activity, include, !active);
        }
        if (!active)
        {
            return;
        }
    }
}
} // namespace atri::win
