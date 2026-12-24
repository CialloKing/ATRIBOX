#include "application/batch_metadata.hpp"
#include "application/sync_internal.hpp"
#include "sync/library_images.hpp"

#include <algorithm>

namespace atri
{
namespace
{
namespace fs = std::filesystem;
using namespace sync;

fs::path Inbox(const fs::path& file)
{
    return Below(fs::canonical(file).parent_path(), "sync-metadata");
}

// 资料请求可能在另一个进程、甚至下次启动时才执行。只接受仍有下载权限的绑定。
void CheckBinding(Database& db, const std::string& remote, const std::string& game)
{
    auto row = db.Prepare("SELECT r.options FROM sync_bindings b JOIN remotes r ON r.id=b.remote_id "
                          "JOIN editions e ON e.id=b.edition_id JOIN games g ON g.id=e.game_id "
                          "WHERE r.id=? AND g.id=? AND g.hidden=0 AND g.deleted_at IS NULL LIMIT 1");
    row.Bind(1, remote);
    row.Bind(2, game);
    try
    {
        if (row.Step())
        {
            const auto policy = RoutePolicy(db, remote, game, Json::parse(row.Text(0)));
            if ((policy.at("direction") == "both" || policy.at("direction") == "download") &&
                policy.at("scope") != "saves")
            {
                return;
            }
        }
    }
    catch (const Json::exception&)
    {
        throw Error(11, "INVALID_REMOTE", "无法读取同步目标的作品策略");
    }
    throw Error(5, "ROUTE_DENIED", "作品已不可见或目标不再允许接收游戏时间");
}

struct Available
{
    Names details;
    bool cover = false;
};

Available KnownSources(Database& db, const std::string& game, const Fields& sources)
{
    // 详情接口至少返回一个名称。仅登记外部 ID 或单独保存封面地址不算已取得详情。
    auto rows = db.Prepare("SELECT m.source,m.field,e.external_id FROM metadata_fields m "
                           "JOIN external_ids e ON e.game_id=m.game_id AND e.source=m.source "
                           "WHERE m.game_id=? AND m.field IN ('name_cn','original','english','cover')");
    rows.Bind(1, game);
    Available known;
    while (rows.Step())
    {
        const auto source = sources.find(rows.Text(0));
        if (source == sources.end() || source->second != rows.Text(2))
        {
            continue;
        }
        if (rows.Text(1) == "cover")
        {
            known.cover = true;
        }
        else
        {
            known.details.insert(rows.Text(0));
        }
    }
    return known;
}
} // namespace

bool sync::MetadataReady(Database& db, const std::string& game, const Fields& sources)
{
    if (sources.empty())
    {
        return true;
    }
    const auto known = KnownSources(db, game, sources);
    if (known.details.size() != sources.size())
    {
        return false;
    }
    if (!known.cover)
    {
        return true;
    }
    try
    {
        return fs::is_regular_file(Below(Inbox(db.File()).parent_path(), "covers/" + game + ".png"));
    }
    catch (const Error&)
    {
        return false;
    }
    catch (const fs::filesystem_error&)
    {
        return false;
    }
}

void sync::QueueMetadata(Database& db, const std::string& remote, const std::string& game,
                         const Fields& sources)
{
    if (sources.empty())
    {
        return;
    }
    fs::path stage;
    try
    {
        if (MetadataReady(db, game, sources))
        {
            return;
        }
        const auto folder = Inbox(db.File());
        // 本地待办只记已确认的来源，不保存标题、凭据、链接或站点响应。重复同步共用同一份。
        Json job;
        job["schema_version"] = 1;
        job["game"] = game;
        job["remote"] = remote;
        job["sources"] = sources;
        const auto bytes = job.dump();
        const auto path = Below(folder, Digest(bytes));
        if (fs::exists(path))
        {
            return;
        }
        fs::create_directories(folder);
        stage = Below(folder, NewId() + ".partial");
        WriteNew(stage, bytes);
        PublishNew(stage, path);
        return;
    }
    catch (const Error&)
    {
        // 身份和会话已提交。下次接收会重新检查缺项，不能因展示资料失败重放同步。
    }
    catch (const fs::filesystem_error&)
    {
    }
    if (!stage.empty())
    {
        std::error_code ignored;
        fs::remove(stage, ignored);
    }
}

std::vector<std::string> PendingMetadata(const Library& library)
{
    std::vector<std::string> pending;
    try
    {
        if (fs::is_directory(library.File().parent_path() / "sync-metadata"))
        {
            for (const auto& entry : fs::directory_iterator(Inbox(library.File())))
            {
                const auto name = Utf8(entry.path().filename());
                if (ValidDigest(name) && !Redirected(entry.path()) && entry.is_regular_file())
                {
                    pending.push_back(name);
                }
            }
        }
    }
    catch (const Error&)
    {
    }
    catch (const fs::filesystem_error&)
    {
    }
    return pending;
}

namespace
{
struct PendingWork
{
    std::string game;
    std::string remote;
    Fields sources;
};

PendingWork ReadWork(const fs::path& path, const std::string& ticket)
{
    const auto bytes = ReadFileBytes(path, 8192);
    // 本地待办可在下次接收时重建，损坏的内容与联网失败都不能触发轮询。
    fs::remove(path);
    try
    {
        const auto job = Json::parse(bytes);
        PendingWork work(job.at("game").get<std::string>(), job.at("remote").get<std::string>(),
                         job.at("sources").get<Fields>());
        if (Digest(bytes) == ticket && job.at("schema_version") == 1 && Identifier(work.game) &&
            Identifier(work.remote) && !work.sources.empty())
        {
            return work;
        }
    }
    catch (const Json::exception&)
    {
    }
    throw Error(11, "INVALID_DOCUMENT", "资料补全任务内容无效");
}

Metadata FillDetails(Database& db, const Library& library, const PendingWork& work,
                     const MetadataRequests& requests)
{
    CheckBinding(db, work.remote, work.game);
    const auto data = library.GetMetadata(work.game);
    if (const auto* error = std::get_if<Error>(&data))
    {
        throw *error;
    }
    const auto& current = std::get<Metadata>(data);
    const auto known = KnownSources(db, work.game, work.sources);
    Subjects patches;
    std::optional<Error> failure;
    for (const auto& [site, external] : work.sources)
    {
        if (!current.external_ids.contains(site) || current.external_ids.at(site) != external)
        {
            throw Error(7, "BINDING_CONFLICT", "已关联的资料条目发生变化");
        }
        if (known.details.contains(site))
        {
            continue;
        }
        CheckBinding(db, work.remote, work.game);
        const BatchQuery query(site, "", work.game, current.revision, external);
        auto found = BatchLookup(library, query, requests);
        if (const auto* error = std::get_if<Error>(&found))
        {
            failure = *error;
            continue;
        }
        auto& subject = std::get<Subjects>(found).front();
        std::erase_if(subject.fields,
                      [&](const auto& entry)
                      {
                          const auto saved = current.alternatives.find(entry.first);
                          return saved != current.alternatives.end() && saved->second.contains(site);
                      });
        if (!subject.fields.empty())
        {
            patches.push_back(std::move(subject));
        }
    }
    if (patches.empty())
    {
        if (failure && !known.cover)
        {
            throw *failure;
        }
        return current;
    }
    CheckBinding(db, work.remote, work.game);
    auto saved = library.ApplySubjects(work.game, patches, current.revision, true);
    if (const auto* error = std::get_if<Error>(&saved))
    {
        throw *error;
    }
    return std::get<Metadata>(std::move(saved));
}

std::string DownloadCover(Database& db, const PendingWork& work, const Metadata& current,
                          const MetadataRequests& requests,
                          const std::function<std::string(const std::string&)>& toPng)
{
    // 移出作品会保留各站原值，合并后的首选封面可能来自已解除关联的站点。
    // 只在 FillDetails 核对过条目 ID 的来源中，按本机字段顺序尝试可用图片。
    const auto& urls = current.alternatives.at("cover");
    const auto order = ReadSourceOrder(db.File());
    std::optional<Error> failure;
    for (const auto& site : order.at("cover"))
    {
        const auto url = urls.find(site);
        if (url == urls.end() || !work.sources.contains(site) || !BatchSourceAvailable(site))
        {
            continue;
        }
        CheckBinding(db, work.remote, work.game);
        storage::Find(db, work.game, current.revision);
        const auto downloaded = requests.cover(url->second);
        if (const auto* error = std::get_if<Error>(&downloaded))
        {
            failure = *error;
            continue;
        }
        auto png = toPng ? toPng(std::get<std::string>(downloaded)) : std::string();
        if (!png.empty())
        {
            return png;
        }
        failure = Error(11, "INVALID_COVER", "无法解码资料站返回的封面");
    }
    if (failure)
    {
        throw *failure;
    }
    return {};
}

void FillCover(Database& db, const PendingWork& work, const Metadata& current,
               const MetadataRequests& requests, const std::function<std::string(const std::string&)>& toPng)
{
    const auto cover = current.fields.find("cover");
    const auto profile = fs::canonical(db.File()).parent_path();
    if (cover == current.fields.end() || cover->second.locked ||
        fs::exists(Below(profile, "covers/" + work.game + ".png")))
    {
        return;
    }
    // 图片解码在事务外，发布时再次防止覆盖下载期间用户选择的封面。
    const auto png = DownloadCover(db, work, current, requests, toPng);
    LibraryCover image(profile, work.game, true);
    if (image.PrepareMissing(png))
    {
        auto writer = storage::OpenLibrary(db.File(), Access::Write);
        Transaction tx(writer);
        CheckBinding(writer, work.remote, work.game);
        storage::Find(writer, work.game, current.revision);
        image.Apply(tx);
    }
}
} // namespace

Result<std::string> FillSyncedMetadata(const Library& library, const std::string& ticket,
                                       const MetadataRequests& requests,
                                       const std::function<std::string(const std::string&)>& toPng)
{
    return storage::Invoke(library.File(), Access::Read,
                           [&](Database& db)
                           {
                               if (!ValidDigest(ticket))
                               {
                                   throw Error(2, "INVALID_IDENTIFIER", "无效的资料补全任务");
                               }
                               save::ScopeLock lock(library.File(), "sync-metadata");
                               const auto path = Below(Inbox(library.File()), ticket);
                               const auto work = ReadWork(path, ticket);
                               const auto current = FillDetails(db, library, work, requests);
                               FillCover(db, work, current, requests, toPng);
                               return work.game;
                           });
}
} // namespace atri
