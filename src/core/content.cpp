#include "core/content.hpp"

#include "core/path.hpp"
#include "core/result.hpp"

#include <blake3.h>

#include <algorithm>
#include <array>
#include <fstream>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#elif defined(__APPLE__)
#include <stdio.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <stdio.h>
#endif

namespace atri
{
namespace fs = std::filesystem;

namespace
{
std::string Finish(const blake3_hasher& hasher)
{
    std::array<unsigned char, BLAKE3_OUT_LEN> bytes;
    blake3_hasher_finalize(&hasher, bytes.data(), bytes.size());
    constexpr auto hex = "0123456789abcdef";
    std::string result;
    result.reserve(bytes.size() * 2);
    for (const auto c : bytes)
    {
        result += hex[c >> 4];
        result += hex[c & 15];
    }
    return result;
}

[[noreturn]] void UnsafePath()
{
    throw Error(11, "UNSAFE_PATH", "位置超出授权范围或包含链接、设备名等不安全路径");
}
} // namespace

std::string Digest(std::string_view bytes)
{
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    blake3_hasher_update(&hasher, bytes.data(), bytes.size());
    return Finish(hasher);
}

Content HashParts(std::size_t count, const std::function<std::string(std::size_t)>& read)
{
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    std::uint64_t size = 0;
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto bytes = read(i);
        blake3_hasher_update(&hasher, bytes.data(), bytes.size());
        size += bytes.size();
    }
    return Content(Finish(hasher), size);
}

bool ValidDigest(const std::string& digest)
{
    return digest.size() == 2 * BLAKE3_OUT_LEN &&
           digest.find_first_not_of("0123456789abcdef") == std::string::npos;
}

Content HashFile(const fs::path& path, const std::function<void(std::string_view)>& consume)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        throw Error(9, "READ_FAILED", "无法打开待校验文件");
    }
    std::vector<char> block(256 * 1024);
    blake3_hasher hasher;
    blake3_hasher_init(&hasher);
    std::uint64_t size = 0;
    while (input)
    {
        input.read(block.data(), static_cast<std::streamsize>(block.size()));
        const auto count = static_cast<std::size_t>(input.gcount());
        blake3_hasher_update(&hasher, block.data(), count);
        if (consume && count)
        {
            consume(std::string_view(block.data(), count));
        }
        size += count;
    }
    if (!input.eof() || input.bad())
    {
        throw Error(9, "READ_FAILED", "文件读取中断");
    }
    return Content(Finish(hasher), size);
}

bool Redirected(const fs::path& path)
{
#ifdef _WIN32
    const auto attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
    {
        const auto error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND)
        {
            throw Error(9, "PATH_UNAVAILABLE", "无法检查文件路径");
        }
        return false;
    }
    return (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    return fs::is_symlink(path);
#endif
}

void RequireComponent(const std::string& name)
{
    // 清单可跨平台传递，所有平台均拒绝 Windows 别名、替代数据流和目录跳转。
    if (name.empty() || name.back() == '.' || name.back() == ' ' ||
        name.find_first_of("/\\:*?\"<>|") != std::string::npos ||
        std::ranges::any_of(name,
                            [](unsigned char c)
                            {
                                return c < 32;
                            }))
    {
        UnsafePath();
    }
    auto stem = name.substr(0, name.find('.'));
    while (!stem.empty() && stem.back() == ' ')
    {
        stem.pop_back();
    }
    for (auto& c : stem)
    {
        if (c >= 'a' && c <= 'z')
        {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    if (stem == "CON" || stem == "AUX" || stem == "PRN" || stem == "NUL" || stem == "CONIN$" ||
        stem == "CONOUT$" ||
        ((stem.starts_with("COM") || stem.starts_with("LPT")) &&
         ((stem.size() == 4 && stem[3] >= '0' && stem[3] <= '9') || stem.substr(3) == "¹" ||
          stem.substr(3) == "²" || stem.substr(3) == "³")))
    {
        UnsafePath();
    }
}

void CheckPath(const fs::path& path)
{
    if (!path.is_absolute())
    {
        UnsafePath();
    }
    auto cursor = path.root_path();
#ifdef _WIN32
    if (cursor.native().starts_with(L"\\\\?\\") || cursor.native().starts_with(L"\\\\.\\"))
    {
        UnsafePath();
    }
#endif
    for (const auto& part : path.relative_path())
    {
        RequireComponent(Utf8(part));
        cursor /= part;
        if (Redirected(cursor))
        {
            UnsafePath();
        }
    }
}

void PublishDirectory(const fs::path& stage, const fs::path& target)
{
    // 先检查再 rename 仍可能覆盖并发创建的空目录。发布时由系统原子拒绝重名。
    CheckPath(stage);
    CheckPath(target);
#ifdef _WIN32
    for (int delay = 10;; delay *= 2)
    {
        if (MoveFileExW(stage.c_str(), target.c_str(), 0))
        {
            return;
        }
        const auto code = GetLastError();
        // Windows 上新写入的 EXE 可能被短暂占用，只重试最后的目录改名。
        if (delay > 160 || (code != ERROR_SHARING_VIOLATION && code != ERROR_ACCESS_DENIED))
        {
            throw fs::filesystem_error("MoveFileExW", stage, target,
                                       std::error_code(code, std::system_category()));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(delay));
    }
#elif defined(__APPLE__)
    if (renamex_np(stage.c_str(), target.c_str(), RENAME_EXCL) != 0)
    {
        throw fs::filesystem_error("renamex_np", stage, target,
                                   std::error_code(errno, std::generic_category()));
    }
#elif defined(__linux__)
    if (renameat2(AT_FDCWD, stage.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) != 0)
    {
        throw fs::filesystem_error("renameat2", stage, target,
                                   std::error_code(errno, std::generic_category()));
    }
#else
    if (fs::exists(target))
    {
        throw Error(7, "DESTINATION_EXISTS", "目标目录已存在");
    }
    fs::rename(stage, target);
#endif
}

fs::path Below(const fs::path& base, const std::string& relative)
{
    auto result = base;
    std::size_t offset = 0;
    for (;;)
    {
        const auto slash = relative.find('/', offset);
        const auto part = relative.substr(offset, slash - offset);
        RequireComponent(part);
        result /= FromUtf8(part);
        if (slash == std::string::npos)
        {
            break;
        }
        offset = slash + 1;
    }
    CheckPath(result);
    return result;
}
} // namespace atri
