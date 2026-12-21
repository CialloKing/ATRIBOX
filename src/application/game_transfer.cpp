#include "application/game_transfer.hpp"
#include <algorithm>

namespace atri::sync
{
namespace fs = std::filesystem;
namespace
{
void Separate(const fs::path& root, const fs::path& profile, const Json& target)
{
    CheckPath(root);
    const auto overlap = [&](const fs::path& path)
    {
        return save::Contains(root, path) || save::Contains(path, root);
    };
    const auto& options = target.at("options");
    if (root == root.root_path() || overlap(profile) ||
        ((target.at("kind") == "local" || target.at("kind") == "smb") &&
         overlap(FromUtf8(target.at("url")))) ||
        (options.contains("key_file") && overlap(FromUtf8(options.at("key_file")))))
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
           name == "settings" || name.ends_with(".sav") || name.ends_with(".ini") || name.ends_with(".cfg") ||
           name.ends_with(".db") || name.ends_with(".key") || name.ends_with(".pem") ||
           name.ends_with(".lnk") || name.ends_with(".url");
}
} // namespace

Json GameFiles(TransferStore& store, const save::Scope& scope, const fs::path& profile, const Json& target,
               const std::vector<std::string>& exclude)
{
    const auto root = scope.executable.parent_path();
    Separate(root, profile, target);
    save::Root rules;
    rules.exclude = exclude;
    // 整棵已确认存档根都留在本机，不能因存档规则内部的排除项反而上传私有设置。
    std::map<std::string, fs::path> sources;
    for (auto it = fs::recursive_directory_iterator(root); it != fs::recursive_directory_iterator(); ++it)
    {
        const auto path = it->path();
        CheckPath(path);
        const auto relative = path.lexically_relative(root).generic_u8string();
        const std::string name(relative.begin(), relative.end());
        if (Private(path) || save::Excluded(rules, name) ||
            std::ranges::any_of(scope.roots,
                                [&](const auto& entry)
                                {
                                    return entry.kind != "registry" && save::Contains(entry.location, path);
                                }))
        {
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
        sources.emplace(name, path);
    }
    if (!sources.contains(Utf8(scope.executable.filename())))
    {
        throw Error(2, "EXECUTABLE_EXCLUDED", "请检查安装目录和排除规则，游戏程序未包含在内");
    }
    store.Initialize();
    Json files = Json::object();
    for (const auto& [name, path] : sources)
    {
        files[name] = store.Upload("game", path);
    }
    return files;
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
    Separate(output, profile, target);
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
            PublishDirectory(staging, output);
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
