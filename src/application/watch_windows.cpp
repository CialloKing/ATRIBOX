#include "application/watch.hpp"

#include "application/store.hpp"
#include "application/worker.hpp"
#include "core/path.hpp"
#include "platform/windows.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <set>
#include <thread>

namespace atri
{
using namespace storage;
using Json = nlohmann::json;
namespace fs = std::filesystem;
namespace
{
Result<WatchedRoots> ReadRoots(const Library& library, bool includePaths)
{
    return Invoke(
        library.File(), Access::Read,
        [&](Database& db)
        {
            Transaction tx(db, Access::Read);
            std::set<std::string> installed;
            if (includePaths)
            {
                auto paths = db.Prepare("SELECT executable FROM installations");
                while (paths.Step())
                {
                    installed.insert(PathKey(FromUtf8(paths.Text(0)).parent_path()));
                }
            }
            auto items =
                db.Prepare("SELECT id,root,depth,ignored,steam,state,CASE WHEN ? THEN matches ELSE '[]' END "
                           "FROM watched_roots ORDER BY root");
            items.Bind(1, includePaths);
            WatchedRoots roots;
            while (items.Step())
            {
                auto& item = roots.emplace_back();
                item.id = items.Text(0);
                item.options.root = FromUtf8(items.Text(1));
                item.options.depth = static_cast<int>(items.Number(2));
                item.options.steam = items.Number(4) != 0;
                item.state = items.Text(5);
                try
                {
                    item.options.ignore = Json::parse(items.Text(3)).get<std::vector<std::string>>();
                    // 旧监听记录可能逐个保存同一目录的程序，读取时也按目录去重。
                    std::set<std::string> pending;
                    for (const auto& path : Json::parse(items.Text(6)).get<std::vector<std::string>>())
                    {
                        const auto folder = PathKey(FromUtf8(path).parent_path());
                        if (!installed.contains(folder) && pending.insert(folder).second)
                        {
                            item.pending.push_back(path);
                        }
                    }
                }
                catch (const Json::exception&)
                {
                    throw Error(11, "INVALID_WATCH", "无法读取目录监听配置");
                }
            }
            tx.Commit();
            return roots;
        });
}

struct Subscription
{
    using Change = std::unique_ptr<void, decltype(&FindCloseChangeNotification)>;
    Change handle = Change(nullptr, FindCloseChangeNotification);
    bool dirty = true;
};

void RefreshRoot(const Library& library, const WatchedRoot& root, Subscription& link)
{
    const auto& path = root.options.root;
    std::error_code error;
    const bool online = fs::is_directory(path, error) && fs::canonical(path, error) == path;
    if (!online)
    {
        link.handle.reset();
    }
    if (online && !link.handle)
    {
        const auto change =
            FindFirstChangeNotificationW(path.c_str(), TRUE,
                                         FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                                             (root.options.steam ? FILE_NOTIFY_CHANGE_LAST_WRITE : 0));
        if (change != INVALID_HANDLE_VALUE)
        {
            link.handle.reset(change);
            link.dirty = true;
        }
    }
    if (link.handle && WaitForSingleObject(link.handle.get(), 0) != WAIT_TIMEOUT)
    {
        link.dirty = true;
        if (!FindNextChangeNotification(link.handle.get()))
        {
            link.handle.reset();
        }
    }
    if (!link.dirty && (link.handle || root.state == "unavailable"))
    {
        return;
    }
    auto paths = Json::array();
    std::string state = "unavailable";
    if (link.handle)
    {
        const auto result = Discover(library, root.options);
        if (const auto* scan = std::get_if<ScanResult>(&result))
        {
            for (const auto& candidate : scan->candidates)
            {
                if (!candidate.Registered())
                {
                    paths.push_back(candidate.executable);
                }
            }
            state = "ready";
        }
    }
    // 盘符断开时保留上次候选。修改配置会生成新 ID，旧扫描不能覆盖新配置。
    const auto stored = Invoke(library.File(), Access::Write,
                               [&](Database& db)
                               {
                                   auto update = db.Prepare(
                                       "UPDATE watched_roots SET state=?1, "
                                       "matches=CASE WHEN ?1='ready' THEN ?2 ELSE matches END WHERE id=?3");
                                   update.Bind(1, state);
                                   update.Bind(2, paths.dump());
                                   update.Bind(3, root.id);
                                   update.Step();
                                   return true;
                               });
    link.dirty = std::holds_alternative<Error>(stored) || (link.handle && state != "ready");
}
} // namespace

Result<WatchedRoots> Watches(const Library& library)
{
    std::error_code error;
    if (!fs::exists(library.File(), error) && !error)
    {
        return WatchedRoots();
    }
    return ReadRoots(library, true);
}

Result<std::string> Watch(const Library& library, const ScanOptions& options)
{
    std::error_code error;
    if (options.all_steam_libraries)
    {
        return Error(2, "INVALID_SCAN_ROOT", "每次只能监听一个 Steam 库，请逐个选择目录");
    }
    if (options.depth < 0 || options.depth > 32 || !fs::is_directory(options.root, error))
    {
        return Error(2, "INVALID_SCAN_ROOT", "监听需要一个可用的目录，深度为 0 到 32");
    }
    const auto worker = ControlWorker(library.File(), WorkerAction::Start);
    if (const auto* failure = std::get_if<Error>(&worker))
    {
        return *failure;
    }
    return Invoke(library.File(), Access::Write,
                  [&](Database& db)
                  {
                      const auto root = fs::canonical(options.root);
                      const auto id = NewId();
                      auto item = db.Prepare(
                          "INSERT OR REPLACE INTO watched_roots(id,path_key,root,depth,ignored,steam) "
                          "VALUES(?,?,?,?,?,?)");
                      item.Bind(1, id);
                      item.Bind(2, PathKey(root));
                      item.Bind(3, Utf8(root));
                      item.Bind(4, options.depth);
                      item.Bind(5, Json(options.ignore).dump());
                      item.Bind(6, options.steam);
                      item.Step();
                      return id;
                  });
}

Result<bool> Unwatch(const Library& library, const std::string& id)
{
    return Invoke(library.File(), Access::Write,
                  [&](Database& db)
                  {
                      auto remove = db.Prepare("DELETE FROM watched_roots WHERE id=?");
                      remove.Bind(1, RequireText(id));
                      remove.Step();
                      return db.Changes() != 0;
                  });
}

void WatchFolders(std::stop_token stop, const Library& library)
{
    using namespace std::chrono_literals;
    std::map<std::string, Subscription> links;
    while (!stop.stop_requested())
    {
        const auto list = ReadRoots(library, false);
        if (const auto* roots = std::get_if<WatchedRoots>(&list))
        {
            std::set<std::string> seen;
            for (const auto& item : *roots)
            {
                if (stop.stop_requested())
                {
                    return;
                }
                seen.insert(item.id);
                RefreshRoot(library, item, links[item.id]);
            }
            std::erase_if(links,
                          [&](const auto& entry)
                          {
                              return !seen.contains(entry.first);
                          });
        }
        for (int i = 0; i < 10 && !stop.stop_requested(); ++i)
        {
            std::this_thread::sleep_for(100ms);
        }
    }
}
} // namespace atri
