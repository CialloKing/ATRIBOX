#include "application/save_internal.hpp"

#include "platform/registry.hpp"

#include <fstream>
#include <set>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace atri::save
{
ScopeLock::ScopeLock(const fs::path& file, const std::string& edition)
{
    const auto key = Digest(storage::PathKey(fs::canonical(file)) + "\n" + edition);
#ifdef _WIN32
    lock_ = CreateMutexW(nullptr, FALSE, (L"Local\\AtriBox.Save." + FromUtf8(key).wstring()).c_str());
    if (lock_)
    {
        const auto result = WaitForSingleObject(lock_, 0);
        if (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED)
        {
            return;
        }
        CloseHandle(lock_);
    }
#else
    const auto path = Below(fs::canonical(file).parent_path(), key + ".lock");
    lock_ = open(path.c_str(), O_CREAT | O_CLOEXEC | O_RDWR | O_NOFOLLOW, 0600);
    if (lock_ != -1)
    {
        if (flock(lock_, LOCK_EX | LOCK_NB) == 0)
        {
            return;
        }
        close(lock_);
    }
#endif
    throw Error(13, "SAVE_BUSY", "该存档范围正在使用", true);
}

ScopeLock::~ScopeLock()
{
#ifdef _WIN32
    ReleaseMutex(lock_);
    CloseHandle(lock_);
#else
    close(lock_);
#endif
}

namespace
{
Json Entry(const Content& data)
{
    Json item;
    item["digest"] = data.digest;
    item["size"] = data.size;
    return item;
}

template <class Write> void Publish(const Objects& objects, const Json& item, Write write)
{
    const auto target = objects.Path(item.at("digest"));
    if (!fs::exists(target))
    {
        fs::create_directories(target.parent_path());
        const auto temp = Below(target.parent_path(), NewId() + ".partial");
        try
        {
            write(temp);
            const auto copied = HashFile(temp);
            if (Entry(copied) != item)
            {
                throw Error(7, "SAVE_CHANGED", "复制期间存档发生变化，请稍后重试", true);
            }
            fs::rename(temp, target);
        }
        catch (...)
        {
            std::error_code ignored;
            fs::remove(temp, ignored);
            throw;
        }
    }
    objects.Verify(item);
}

bool Matches(const std::string& mask, const std::string& text)
{
    std::size_t i = 0, j = 0, star = std::string::npos, retry = 0;
    while (j < text.size())
    {
        if (i < mask.size() && (mask[i] == '?' || mask[i] == text[j]))
        {
            ++i;
            ++j;
        }
        else if (i < mask.size() && mask[i] == '*')
        {
            star = i++;
            retry = j;
        }
        else if (star != std::string::npos)
        {
            i = star + 1;
            j = ++retry;
        }
        else
        {
            return false;
        }
    }
    return mask.find_first_not_of('*', i) == std::string::npos;
}
} // namespace

Objects::Objects(const fs::path& database) : folder_(fs::canonical(database).parent_path() / "objects")
{
}

fs::path Objects::Path(const std::string& digest) const
{
    if (!ValidDigest(digest))
    {
        throw Error(11, "INVALID_DIGEST", "存档对象摘要无效");
    }
    return Below(folder_, digest.substr(0, 2) + "/" + digest);
}

fs::path Objects::Verify(const Json& entry) const
{
    const auto path = Path(entry.at("digest"));
    if (!fs::is_regular_file(path) || Entry(HashFile(path)) != entry)
    {
        throw Error(11, "DAMAGED_OBJECT", "缺少存档对象或内容校验失败");
    }
    return path;
}

Json Objects::Put(const fs::path& path, bool store) const
{
    const auto before = fs::last_write_time(path);
    auto result = Entry(HashFile(path));
    if (store)
    {
        Publish(*this, result,
                [&](const fs::path& temp)
                {
                    fs::copy_file(path, temp);
                });
    }
    if (before != fs::last_write_time(path) || fs::file_size(path) != result.at("size"))
    {
        throw Error(7, "SAVE_CHANGED", "存档仍在写入，请稍后重试", true);
    }
    return result;
}

Json Objects::PutBytes(const std::string& bytes, bool store) const
{
    auto result = Entry(Content(Digest(bytes), bytes.size()));
    if (store)
    {
        Publish(*this, result,
                [&](const fs::path& temp)
                {
                    std::ofstream output(temp, std::ios::binary);
                    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                    output.close();
                    if (!output)
                    {
                        throw Error(9, "WRITE_FAILED", "无法保存存档对象");
                    }
                });
    }
    return result;
}

bool Excluded(const Root& root, const std::string& relative)
{
    auto path = FromUtf8(relative);
    while (!path.empty() && path != path.parent_path())
    {
        const auto name = Utf8(path.filename());
        const auto text = path.generic_u8string();
        const auto full = std::string(text.begin(), text.end());
        for (const auto& mask : root.exclude)
        {
            if (Matches(mask, name) || Matches(mask, full))
            {
                return true;
            }
        }
        path = path.parent_path();
    }
    return false;
}

Json Layout(const Scope& scope)
{
    Json roots = Json::object();
    // 离线时间线即使在游戏磁盘未挂载时，也能核对逻辑根，无需访问安装路径。
    for (const auto& root : scope.definition.at("roots"))
    {
        roots[root.at("id").get<std::string>()] = root.value("kind", "directory");
    }
    return roots;
}

std::int64_t FileTimeTicks(fs::file_time_type time)
{
    // libc++ 的文件时钟可用 128 位计数。保留本机刻度，统一交给 JSON 和 to_string 支持的整数类型。
    return static_cast<std::int64_t>(time.time_since_epoch().count());
}

Json Capture(const Objects& objects, const Scope& scope, bool store, bool timestamps, Json* selection)
{
    auto read = [&](const fs::path& path)
    {
        if (!timestamps)
        {
            return objects.Put(path, store);
        }
        // 运行期间只轮询大小和修改时间，变更后再按完整内容验证。
        Json stamp;
        stamp["time"] = FileTimeTicks(fs::last_write_time(path));
        stamp["size"] = fs::file_size(path);
        return stamp;
    };
    auto entries = Json::object();
    std::set<std::string> keys;
    for (const auto& root : scope.roots)
    {
        const auto prefix = root.id + "/";
        if (selection)
        {
            auto& record = (*selection)[root.id];
            record["kind"] = root.kind;
            record["included"] = Json::object();
            record["excluded"] = Json::array();
        }
#ifdef _WIN32
        if (root.kind == "registry")
        {
            const auto bytes = ReadRegistry(root.location);
            if (!bytes.empty())
            {
                CheckRegistry(bytes);
                entries[prefix + "registry.cbor"] = objects.PutBytes(bytes, store);
            }
            continue;
        }
#endif
        CheckPath(root.location);
        if (!fs::exists(root.location))
        {
            if (!fs::is_directory(root.location.root_path()))
            {
                throw Error(9, "SAVE_OFFLINE", "存档所在磁盘不可用");
            }
            continue;
        }
        if (root.kind == "file")
        {
            entries[prefix + "file"] = read(root.location);
            continue;
        }
        for (fs::recursive_directory_iterator it(root.location); it != fs::recursive_directory_iterator();
             ++it)
        {
            const auto relative = it->path().lexically_relative(root.location).generic_u8string();
            const std::string name(relative.begin(), relative.end());
            if (Excluded(root, name))
            {
                if (selection)
                {
                    (*selection)[root.id]["excluded"].push_back(name);
                }
                it.disable_recursion_pending();
                continue;
            }
            const auto path = Below(root.location, name);
            if (fs::is_directory(path))
            {
                continue;
            }
            if (!fs::is_regular_file(path) || !keys.insert(storage::PathKey(path)).second)
            {
                throw Error(11, "UNSAFE_PATH", "存档目录含特殊文件或路径冲突");
            }
            entries[prefix + name] = read(path);
        }
    }
    return entries;
}

Json Selection(const Objects& objects, const Scope& scope)
{
    Json result;
    auto& groups = result["roots"] = Json::object();
    // 与备份共用同一次筛选，预览只统计大小，不写入内容对象，也不回传本机绝对路径。
    const auto entries = Capture(objects, scope, false, true, &groups);
    std::uint64_t total = 0;
    for (const auto& [key, entry] : entries.items())
    {
        const auto slash = key.find('/');
        const auto size = entry.at("size").get<std::uint64_t>();
        if (size > UINT64_MAX - total)
        {
            throw Error(11, "SAVE_TOO_LARGE", "存档总大小超出支持范围");
        }
        groups.at(key.substr(0, slash))["included"][key.substr(slash + 1)] = size;
        total += size;
    }
    result["dry_run"] = true;
    result["game_id"] = scope.game;
    result["edition_id"] = scope.edition;
    result["installation_id"] = scope.installation;
    result["count"] = entries.size();
    result["size"] = total;
    return result;
}
} // namespace atri::save
