#include "application/game_transfer.hpp"
#include <algorithm>

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
void Separate(const fs::path& root, const fs::path& profile, const Json* target = nullptr)
{
    CheckPath(root);
    const auto overlap = [&](const fs::path& path)
    {
        return save::Contains(root, path) || save::Contains(path, root);
    };
    if (root == root.root_path() || overlap(profile) ||
        (target && (target->at("kind") == "local" || target->at("kind") == "smb") &&
         overlap(FromUtf8(target->at("url")))) ||
        (target && target->at("options").contains("key_file") &&
         overlap(FromUtf8(target->at("options").at("key_file")))))
    {
        throw Error(11, "UNSAFE_PATH", "游戏目录与档案、密钥、同步目标或磁盘根重叠");
    }
}

bool Private(const fs::path& path)
{
    auto name = Utf8(path.filename());
    for (auto& c : name)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return name.starts_with(".") || name == "save" || name == "savedata" || name == "saves" ||
           name == "screenshots" || name == "screenshot" || name == "userdata" || name == "config" ||
           name == "settings" || name == "preferences" || name == "credentials" || name == "captures" ||
           name == "saved" || name == "user_data" || name.starts_with("settings.") ||
           name.starts_with("preferences.") || name.starts_with("config.") ||
           name.starts_with("screenshot_") || name.starts_with("screenshot-") || name == "credentials.json" ||
           name == "token.json" || name.ends_with(".sav") || name.ends_with(".rpgsave") ||
           name.ends_with(".ini") || name.ends_with(".cfg") || name.ends_with(".db") ||
           name.ends_with(".db-wal") || name.ends_with(".db-shm") || name.ends_with(".sqlite") ||
           name.ends_with(".sqlite3") || name.ends_with(".key") || name.ends_with(".pem") ||
           name.ends_with(".pfx") || name.ends_with(".p12") || name.ends_with(".lnk") ||
           name.ends_with(".url");
}

std::string Protection(const save::Scope& scope, const save::Root& rules, const std::string& name,
                       const fs::path& path)
{
    for (const auto& root : scope.roots)
    {
        if (root.kind != "registry" && save::Contains(root.location, path))
        {
            return "save_root";
        }
    }
    if (Private(path))
    {
        return "private";
    }
    return save::Excluded(rules, name) ? "pattern" : "";
}

std::uint64_t WalkFiles(const save::Scope& scope, const SyncRequest& request, Json& revision, Json& result,
                        GameSources* sources, bool allowMissing = false)
{
    const auto root = scope.executable.parent_path();
    save::Root rules;
    rules.exclude = request.exclude;
    if (request.preview)
    {
        result["excluded"] = Json::object();
    }
    // 整棵已确认存档根都留在本机，不能因存档规则内部的排除项反而上传私有设置。
    bool found = false;
    std::uint64_t size = 0;
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it)
    {
        const auto path = it->path();
        CheckPath(path);
        const auto relative = path.lexically_relative(root).generic_u8string();
        const std::string name(relative.begin(), relative.end());
        const auto reason = Protection(scope, rules, name, path);
        if (!reason.empty())
        {
            if (request.preview)
            {
                result["excluded"][name] = reason;
            }
            it.disable_recursion_pending();
            continue;
        }
        if (it->is_directory())
        {
            continue;
        }
        if (!it->is_regular_file() || fs::hard_link_count(path) != 1 || it.depth() >= 128)
        {
            throw Error(11, "UNSAFE_PATH", "本体目录存在链接、非普通文件或过深的子目录");
        }
        const auto bytes = it->file_size();
        Require(bytes <= UINT64_MAX - size);
        size += bytes;
        if (request.preview || !request.expectedState.empty())
        {
            // 先核对预览过的文件清单，避免把确认期间新增的文件直接发往远端。
            auto& item = revision["game_files"][name];
            item["size"] = bytes;
            item["modified"] = it->last_write_time().time_since_epoch().count();
        }
        found |= path == scope.executable;
        if (sources)
        {
            sources->emplace(name, path);
        }
    }
    if (!found && !allowMissing)
    {
        throw Error(2, "EXECUTABLE_EXCLUDED", "请检查安装目录和排除规则，游戏程序未包含在内");
    }
    return size;
}
} // namespace

std::string ProtectedFile(const save::Scope& scope, const save::Root& rules, const std::string& name)
{
    const auto root = scope.executable.parent_path();
    auto path = Below(root, name);
    for (const auto& entry : scope.roots)
    {
        // 不能用文件占据尚未创建的存档目录的上级位置。
        if (entry.kind != "registry" && save::Contains(path, entry.location))
        {
            return "save_root";
        }
    }
    // 目标清单可来自另一设备。不存在的子目录也要按本机每一级的保护规则核对。
    while (path != root)
    {
        const auto reason = Protection(scope, rules, name, path);
        if (!reason.empty())
        {
            return reason;
        }
        path = path.parent_path();
    }
    return "";
}

std::uint64_t GameSize(const save::Scope& scope, const fs::path& profile)
{
    Separate(scope.executable.parent_path(), profile);
    Json revision, result;
    return WalkFiles(scope, SyncRequest(), revision, result, nullptr);
}

GameSources SelectGameFiles(const save::Scope& scope, const fs::path& profile, const Json* target,
                            const SyncRequest& request, Json& revision, Json& result, bool allowMissing)
{
    Separate(scope.executable.parent_path(), profile, target);
    GameSources sources;
    result["size"] = WalkFiles(scope, request, revision, result, &sources, allowMissing);
    result["files"] = sources.size();
    return sources;
}

Json ExportGame(TransferStore& store, const Catalog& catalog, const fs::path& profile, const Json& target,
                const SyncRequest& request)
{
    if (!catalog.games.contains(request.gameBatch))
    {
        throw Error(3, "BATCH_NOT_FOUND", "未找到所选本体批次");
    }
    const auto& batch = catalog.games.at(request.gameBatch);
    const auto& files = batch.at("files");
    const auto& output = request.output;
    Separate(output, profile, &target);
    if (fs::exists(output) || !fs::is_directory(output.parent_path()))
    {
        throw Error(7, "DESTINATION_EXISTS", "请选择现有目录下尚不存在的新文件夹");
    }
    Json result;
    result["dry_run"] = request.preview;
    result["batch"] = request.gameBatch;
    result["remote_edition"] = batch.at("edition_id");
    result["files"] = files.size();
    std::uint64_t size = 0;
    for (const auto& [name, file] : files.items())
    {
        Below(output, name);
        const auto n = file.at("size").get<std::uint64_t>();
        Require(n <= UINT64_MAX - size);
        size += n;
    }
    result["size"] = size;
    if (!request.preview)
    {
        if (fs::space(output.parent_path()).available < size)
        {
            throw Error(9, "NO_SPACE", "目标目录空间不足");
        }
        // 只发布已复核的新目录，不替换现有安装、自动注册或启动下载的程序。
        const auto staging = Below(output.parent_path(), ".atribox-" + NewId());
        Require(fs::create_directory(staging));
        try
        {
            for (const auto& [name, file] : files.items())
            {
                const auto path = Below(staging, name);
                fs::create_directories(path.parent_path());
                store.Download("game", file, path);
            }
            CheckPath(output);
            Require(!fs::exists(output));
            PublishNew(staging, output);
        }
        catch (...)
        {
            std::error_code ignored;
            fs::remove_all(staging, ignored);
            throw;
        }
    }
    result["transfer"] = store.Counts();
    return result;
}
} // namespace atri::sync
