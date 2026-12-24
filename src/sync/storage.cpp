#include "sync/storage.hpp"
#include "platform/remote.hpp"

#include "application/save_internal.hpp"
#include "sync/cipher.hpp"
#include "sync/repository.hpp"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <ranges>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
[[noreturn]] void Invalid(const char* reason)
{
    throw Error(2, "INVALID_REMOTE", reason);
}

bool Token(const std::string& text)
{
    return !text.empty() && text.size() <= 80 &&
           text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
               std::string::npos;
}

std::string NetworkLocation(std::string url, const RemoteOptions& options)
{
    const bool ssh = options.kind == "sftp";
    if (!ssh && options.kind != "webdav" && options.kind != "s3")
    {
        Invalid("不支持该同步目标类型，请检查 --kind。");
    }
    if (!url.starts_with(ssh ? "sftp://" : "https://"))
    {
        Invalid(ssh ? "SFTP 地址应以 sftp:// 开头。" : "WebDAV 和 S3 地址应以 https:// 开头。");
    }
    if (url.size() > 4096)
    {
        Invalid("网络地址超过 4096 字节，请缩短地址。");
    }
    if (url.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:/_.-~[]") !=
        std::string::npos)
    {
        Invalid("请使用 ASCII 网络地址，移除账号、密码、查询参数和片段。");
    }
    const auto start = url.find("//") + 2;
    const auto slash = url.find('/', start);
    if (slash == start || url.ends_with("://"))
    {
        Invalid("网络地址缺少服务器主机名。");
    }
    if (url.find("//", start) != std::string::npos ||
        (slash != std::string::npos && url.find(':', slash) != std::string::npos))
    {
        Invalid("目标目录路径中不能包含重复斜杠或冒号。");
    }
    if (!url.ends_with('/'))
    {
        url += '/';
    }
    if (options.kind == "s3" && url.find('/', start) + 1 >= url.size())
    {
        Invalid("S3 地址需要在主机名后指定存储桶。");
    }
    if (url.find("/../") != std::string::npos || url.find("/./") != std::string::npos)
    {
        Invalid("目标路径不能包含 . 或 .. 目录。");
    }
    if (ssh &&
        ((options.hostKey.size() != 43 && options.hostKey.size() != 44) ||
         options.hostKey.find_first_not_of(
             "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+/=") != std::string::npos))
    {
        Invalid("请填写 SFTP 主机 SHA256 指纹的 Base64 部分，长度为 43 或 44 个字符。");
    }
    if (!Token(options.region))
    {
        Invalid("区域名称应为 1 至 80 个英文字母、数字、下划线或短横线。");
    }
    return url;
}

// 只有目标目录的 I/O 错误进入离线队列。保留不安全路径和内容校验失败的原有语义。
template <typename Operation> auto AccessFolder(Operation operation)
{
    try
    {
        return operation();
    }
    catch (const fs::filesystem_error&)
    {
        throw Error(8, "REMOTE_UNAVAILABLE", "目标目录不可用，请检查挂载和访问权限", true);
    }
    catch (const Error& error)
    {
        if (error.code == "PATH_UNAVAILABLE" || error.code == "WRITE_FAILED")
        {
            throw Error(error.exit_code, error.code, error.message, true);
        }
        throw;
    }
}

class Folder final : public Storage
{
  public:
    explicit Folder(const Json& target)
        : root_(FromUtf8(target.at("url"))), rate_(target.at("options").at("limit_kib").get<int>())
    {
    }
    Names List() override
    {
        return AccessFolder(
            [&]
            {
                CheckPath(root_);
                if (!fs::is_directory(root_))
                {
                    throw Error(8, "REMOTE_UNAVAILABLE", "目标目录未挂载或不可用", true);
                }
                return Entries();
            });
    }
    std::string Read(const std::string& name) override
    {
        auto bytes = AccessFolder(
            [&]
            {
                return ReadFileBytes(Below(root_, name), maxObject, traffic);
            });
        Wait(bytes.size());
        return bytes;
    }
    void Write(const std::string& name, const std::string& bytes) override
    {
        AccessFolder(
            [&]
            {
                Publish(name, bytes);
            });
    }

  private:
    Names Entries() const
    {
        // 目录迭代没有快照语义。先固定已发布批次，再枚举这些批次依赖的清单和块，
        // 否则可能先扫过块所在的位置、再读到刚发布的标志，误报内容缺失。
        Names published;
        for (const auto& entry : fs::directory_iterator(root_))
        {
            const auto name = Utf8(entry.path().filename());
            if (name.starts_with("a6-d-"))
            {
                published.insert(name);
            }
        }
        Names result;
        for (const auto& entry : fs::directory_iterator(root_))
        {
            const auto name = Utf8(entry.path().filename());
            // 写入中的临时文件可能被独占，也可能已重命名。读取方从不打开它。
            if (name.ends_with(".partial") && Identifier(name.substr(0, name.size() - 8)))
            {
                continue;
            }
            if (Redirected(entry.path()) || !entry.is_regular_file() ||
                fs::hard_link_count(entry.path()) != 1)
            {
                throw Error(11, "UNSAFE_PATH", "同步目录包含链接或非普通文件");
            }
            if (!name.ends_with(".partial") && (!name.starts_with("a6-d-") || published.contains(name)))
            {
                result.insert(name);
            }
        }
        return result;
    }
    void Publish(const std::string& name, const std::string& bytes)
    {
        const auto dest = Below(root_, name);
        if (fs::exists(dest))
        {
            Require(Read(name) == bytes);
            return;
        }
        Wait(bytes.size());
        const auto temp = Below(root_, NewId() + ".partial");
        WriteNew(temp, bytes, traffic);
        try
        {
            PublishNew(temp, dest);
        }
        catch (const fs::filesystem_error&)
        {
            std::error_code ignored;
            fs::remove(temp, ignored);
            // 两台设备可同时发布相同内容，只接受逐字节相同的已发布件。
            if (!fs::exists(dest))
            {
                throw;
            }
            Require(Read(name) == bytes);
        }
        catch (...)
        {
            std::error_code ignored;
            fs::remove(temp, ignored);
            throw;
        }
    }

    void Wait(std::size_t bytes) const
    {
        if (rate_ > 0)
        {
            std::this_thread::sleep_for(
                std::chrono::duration<double>(static_cast<double>(bytes) / (1024.0 * rate_)));
        }
    }
    fs::path root_;
    int rate_;
};
} // namespace

void CheckPolicy(const std::string& direction, const std::string& scope, const std::string& trigger)
{
    if (direction != "both" && direction != "upload" && direction != "download" && direction != "disabled")
    {
        Invalid("传输方向请选择 both、upload、download 或 disabled。");
    }
    if (scope != "sessions" && scope != "saves" && scope != "both")
    {
        Invalid("常规同步范围请选择 sessions、saves 或 both。");
    }
    if (trigger != "normal" && trigger != "manual" && trigger != "retry" && trigger != "changes")
    {
        Invalid("同步时机请选择 normal、manual、retry 或 changes。");
    }
}

bool ValidEncryption(const std::string& mode, bool git)
{
    if (!git && mode.ends_with(",library"))
    {
        const auto base = mode.substr(0, mode.size() - 8);
        return base == "sessions" || base == "saves" || base == "sessions,saves" || base == "game" ||
               base == "files";
    }
    return mode == "none" || mode == "sessions" || mode == "saves" || mode == "sessions,saves" ||
           (!git && (mode == "all" || mode == "game" || mode == "files" || mode == "library"));
}

std::string Location(const fs::path& database, const std::string& url, const RemoteOptions& o, Json& settings)
{
    CheckPolicy(o.direction, o.scope, o.trigger);
    auto mode = o.encrypt;
    // 同一组选项使用同一目标校验值，不受参数顺序影响。
    if (mode.find(',') != mode.npos)
    {
        Names parts;
        for (auto part : mode | std::views::split(','))
        {
            if (!parts.emplace(part.begin(), part.end()).second)
            {
                Invalid("加密范围包含重复项目，请每种数据只指定一次。");
            }
        }
        mode.clear();
        for (const auto* part : {"sessions", "saves", "files", "game", "library"})
        {
            if (parts.erase(part))
            {
                if (!mode.empty())
                {
                    mode += ",";
                }
                mode += part;
            }
        }
        if (!parts.empty())
        {
            Invalid("加密范围中含有未知的数据类型，请检查 --encrypt。");
        }
    }
    if (!o.credential.empty() && !Token(o.credential))
    {
        Invalid("凭据名应为 1 至 80 个英文字母、数字、下划线或短横线，请勿填写密码。");
    }
    if (o.limitKiB < 0)
    {
        Invalid("传输限速不能为负数，0 表示不限速。");
    }
    if (!ValidEncryption(mode, o.kind == "git"))
    {
        Invalid(o.kind == "git" ? "Git 仅支持 none、sessions、saves 或 sessions,saves 加密范围。"
                                : "当前目标不支持所选加密范围组合，请核对 --encrypt。");
    }
    if (o.keyFile.empty() != (mode == "none"))
    {
        Invalid(o.keyFile.empty() ? "已启用加密，请选择本机密钥文件。"
                                  : "未启用加密，请移除密钥文件或选择加密范围。");
    }
    if (o.kind != "sftp" && !o.hostKey.empty())
    {
        Invalid("主机指纹选项仅适用于 SFTP 目标。");
    }
    const bool folder = o.kind == "local" || o.kind == "smb";
    if ((folder || o.kind == "git") && !o.credential.empty() && o.keyFile.empty())
    {
        Invalid(o.kind == "git" ? "Git 凭据名仅用于解锁加密密钥。仓库登录请使用 GitHub CLI 或系统 Git。"
                                : "本地和共享目录的凭据名仅用于解锁加密密钥。");
    }
    settings["direction"] = o.direction;
    settings["scope"] = o.scope;
    settings["trigger"] = o.trigger;
    settings["credential"] = o.credential;
    settings["encrypt"] = mode;
    if (!o.keyFile.empty())
    {
        const auto key = FromUtf8(o.keyFile);
        CheckPath(key);
        storage::CheckLocalDatabase(key);
        std::error_code ec;
        if (!fs::is_regular_file(key, ec))
        {
            throw UnlockError(2, "INVALID_REMOTE", "本机密钥文件缺失或无法读取。");
        }
        settings["key_file"] = Utf8(key);
    }
    if (o.kind == "git")
    {
        const auto location = GitLocation(url);
        if (o.limitKiB)
        {
            Invalid("Git 目标不支持应用内限速，请移除限速设置。");
        }
        if (!o.keyFile.empty() && FromUtf8(location).is_absolute() &&
            save::Contains(FromUtf8(location), FromUtf8(o.keyFile)))
        {
            Invalid("本机密钥不能放在 Git 裸仓库内，请选择仓库之外的文件。");
        }
        return location;
    }
    settings["region"] = o.region;
    settings["host_key"] = o.hostKey;
    settings["limit_kib"] = o.limitKiB;
    if (folder)
    {
        auto path = FromUtf8(url);
        if (path.filename().empty())
        {
            path = path.parent_path();
        }
        CheckPath(path);
        path.make_preferred();
        const auto profile = fs::canonical(database).parent_path();
        if (path == path.root_path())
        {
            Invalid("不能使用磁盘根目录，请选择独立的同步子目录。");
        }
        if (save::Contains(path, profile) || save::Contains(profile, path))
        {
            Invalid("同步目录与本机档案目录不能相同或互相包含。");
        }
        if (!o.keyFile.empty() && save::Contains(path, FromUtf8(o.keyFile)))
        {
            Invalid("本机密钥不能位于同步目录内，请选择独立位置。");
        }
        return Utf8(path);
    }
    return NetworkLocation(url, o);
}

std::string ReadFileBytes(const fs::path& path, std::size_t limit, Traffic* traffic)
{
    CheckPath(path);
    const auto size = fs::is_regular_file(path) ? fs::file_size(path) : UINT64_MAX;
    if (size > limit)
    {
        throw Error(11, "INVALID_OBJECT", "对象缺失或超过大小上限");
    }
    std::ifstream input(path, std::ios::binary);
    std::string result(static_cast<std::size_t>(size), '\0');
    input.read(result.data(), static_cast<std::streamsize>(result.size()));
    if (traffic)
    {
        traffic->downloaded += input.gcount();
    }
    if (!input || input.peek() != EOF)
    {
        throw Error(9, "READ_FAILED", "读取同步对象失败", true);
    }
    return result;
}

void WriteNew(const fs::path& path, std::string_view bytes, Traffic* traffic)
{
    CheckPath(path);
    // 独占新建，尤其不能截断现有的密钥、硬链接或其他用户文件。
#ifdef _WIN32
    const auto file =
        CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        DWORD written = 0;
        const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                        written == bytes.size();
        if (traffic)
        {
            traffic->uploaded += written;
        }
        if (CloseHandle(file) && ok)
        {
            return;
        }
    }
#else
    const auto file = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (file >= 0)
    {
        const auto written = write(file, bytes.data(), bytes.size());
        if (traffic && written > 0)
        {
            traffic->uploaded += written;
        }
        if (close(file) == 0 && written == static_cast<ssize_t>(bytes.size()))
        {
            return;
        }
    }
#endif
    throw Error(9, "WRITE_FAILED", "无法新建文件，请检查路径、空间和已有文件");
}

std::unique_ptr<Storage> OpenStorage(const Json& target)
{
    if (target.at("kind") == "local" || target.at("kind") == "smb")
    {
        return std::make_unique<Folder>(target);
    }
    return OpenNetwork(target);
}
} // namespace atri::sync
