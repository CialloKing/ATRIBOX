#include "application/installation.hpp"
#include "application/game_transfer.hpp"

#include <algorithm>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

#include <shlobj.h>
#endif

namespace atri
{
namespace sync
{
namespace
{
namespace fs = std::filesystem;

[[noreturn]] void Changed()
{
    throw Error(7, "PLAN_CHANGED", "安装目录、存档规则或文件内容已变化，请重新预览");
}

void CheckDirectory(const fs::path& root)
{
    CheckPath(root);
    if (root == root.root_path() || fs::exists(root / ".git"))
    {
        throw Error(11, "UNSAFE_PATH", "请选择独立的游戏安装目录");
    }
#ifdef _WIN32
    // 程序可能直接登记在下载或桌面等公共目录，不能据此把整个目录当成游戏。
    for (const auto* id :
         {&FOLDERID_Profile, &FOLDERID_Desktop, &FOLDERID_Documents, &FOLDERID_Downloads,
          &FOLDERID_SavedGames, &FOLDERID_LocalAppData, &FOLDERID_RoamingAppData, &FOLDERID_ProgramFiles,
          &FOLDERID_ProgramFilesX86, &FOLDERID_ProgramData, &FOLDERID_Windows})
    {
        PWSTR raw = nullptr;
        const auto result = SHGetKnownFolderPath(*id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> folder(raw, CoTaskMemFree);
        if (SUCCEEDED(result) &&
            (save::Contains(root, raw) || (id == &FOLDERID_Windows && save::Contains(raw, root))))
        {
            throw Error(11, "UNSAFE_PATH", "不能将系统或个人目录整体作为游戏本体");
        }
    }
#endif
}

void CheckInstallation(Database& db, const save::Scope& scope)
{
    save::Guard(db, scope.edition);
    const auto root = scope.executable.parent_path();
    CheckDirectory(root);
    // 不允许把同一目录下其他程序的文件当作本次安装的本体，也不展开隐藏安装的路径。
    auto rows = db.Prepare(R"sql(
        SELECT executable,1 FROM local_installations WHERE id<>?1
        UNION ALL SELECT executable,0 FROM local_programs WHERE installation_id<>?1
        UNION ALL SELECT location,0 FROM remotes WHERE kind IN ('local','smb','git')
        UNION ALL SELECT json_extract(options,'$.key_file'),0 FROM remotes
                  WHERE json_type(options,'$.key_file')='text'
        UNION ALL SELECT json_extract(j.value,'$.path'),0 FROM save_rules r,json_each(r.definition,'$.roots') j
                  WHERE r.installation_id IN (SELECT id FROM local_installations) AND r.installation_id<>?1
                  AND json_extract(j.value,'$.base')='absolute'
    )sql");
    rows.Bind(1, scope.installation);
    while (rows.Step())
    {
        auto path = FromUtf8(rows.Text(0));
        if (rows.Number(1))
        {
            path = path.parent_path();
        }
        if (path.is_absolute() && (save::Contains(root, path) || save::Contains(path, root)))
        {
            throw Error(11, "UNSAFE_PATH", "安装目录与其他程序、密钥或同步目标重叠");
        }
    }
    auto idle = db.Prepare("SELECT 1 FROM save_rules WHERE installation_id=? AND activity='idle'");
    idle.Bind(1, scope.installation);
    if (!idle.Step())
    {
        throw Error(10, "GAME_RUNNING", "请等待游戏和自动备份结束");
    }
    save::CheckStopped(db, scope);
}

Content ReadContent(const fs::path& path)
{
    CheckPath(path);
    if (!fs::is_regular_file(path) || fs::hard_link_count(path) != 1)
    {
        throw Error(11, "UNSAFE_PATH", "本体只能包含独立的普通文件");
    }
    return HashFile(path);
}

struct Change
{
    fs::path path, backup, staged;
    Content before, after;
    bool saved = false, published = false;
};

class FilePlan
{
  public:
    explicit FilePlan(const save::Scope& scope)
        : root_(scope.executable.parent_path()), stage_(Below(root_, ".atribox-work-" + NewId()))
    {
        report["installation_id"] = scope.installation;
        report["edition_id"] = scope.edition;
        report["game_id"] = scope.game;
        report["revision"] = scope.gameRevision;
        report["rule_revision"] = scope.revision;
        report["directory"] = Utf8(root_);
        report["program"] = Utf8(scope.executable.filename());
        report["remove"] = Json::array();
        report["protected"] = Json::object();
        report["remove_bytes"] = 0;
    }

    void Scan(const save::Scope& scope, const fs::path& profile, const std::vector<std::string>& exclude,
              const Json* files = nullptr, bool prune = false)
    {
        SyncRequest selection;
        selection.preview = true;
        selection.exclude = exclude;
        Json revision, result;
        const auto local =
            SelectGameFiles(scope, profile, nullptr, selection, revision, result, files != nullptr);
        report["protected"] = result.at("excluded");
        for (const auto& [name, reason] : report.at("protected").items())
        {
            if (name.starts_with(".atribox-work-"))
            {
                throw Error(7, "GAME_ROLLBACK_REQUIRED", "安装目录含有上次的暂存文件，请先核对原件");
            }
        }
        Json state;
        state["executable"] = Utf8(scope.executable);
        state["rules"] = scope.definition;
        state["exclude"] = exclude;
        std::uint64_t removed = 0, required = 0;
        std::map<std::string, std::string> names;
        for (const auto& [name, path] : local)
        {
            names.emplace(storage::PathKey(path), name);
            if (files && !files->contains(name) && !prune)
            {
                report["protected"][name] = "local_only";
                continue;
            }
            auto& change = changes_[name];
            change.path = path;
            change.backup = Below(stage_, "old/" + name);
            change.before = ReadContent(path);
            state["current"][name] = change.before.digest;
            if (!files || !files->contains(name))
            {
                report["remove"].push_back(name);
                removed += change.before.size;
            }
        }
        if (files)
        {
            report["prune"] = prune;
            report["add"] = Json::array();
            report["replace"] = Json::array();
            save::Root rules;
            rules.exclude = exclude;
            const auto program = Utf8(scope.executable.filename());
            if (!files->contains(program) || !ProtectedFile(scope, rules, program).empty())
            {
                throw Error(7, "EXECUTABLE_EXCLUDED", "批次必须包含本机登记的程序，且不能排除该程序");
            }
            for (const auto& [name, file] : files->items())
            {
                const auto why = ProtectedFile(scope, rules, name);
                if (!why.empty())
                {
                    report["protected"][name] = why;
                    continue;
                }
                const auto path = Below(root_, name);
                const auto key = storage::PathKey(path);
                if ((names.contains(key) && names.at(key) != name) ||
                    (fs::exists(path) && !local.contains(name)))
                {
                    throw Error(7, "DESTINATION_EXISTS", "批次与本机目录或文件名冲突，请改用新目录导出");
                }
                auto& change = changes_[name];
                change.path = path;
                change.after = Content(file.at("digest"), file.at("size"));
                if (change.before == change.after)
                {
                    unchanged_.emplace(path, change.before);
                    changes_.erase(name);
                    continue;
                }
                change.staged = Below(stage_, "new/" + name);
                report[change.backup.empty() ? "add" : "replace"].push_back(name);
                Require(change.after.size <= UINT64_MAX - required);
                required += change.after.size;
            }
            report["staging_bytes"] = required;
        }
        report["remove_bytes"] = removed;
        report["plan"] = Digest(report.dump() + state.dump());
    }

    void Apply(Database& db, const save::Scope& scope, TransferStore* store = nullptr,
               const Json* files = nullptr)
    {
        // 原件先在安装卷上改名。数据库提交之前不删除任何原件，失败时按相反顺序复原。
        if (!fs::create_directory(stage_))
        {
            throw Error(9, "DESTINATION_EXISTS", "无法独占本体暂存目录");
        }
        try
        {
            WriteNew(Below(stage_, "plan.json"), report.dump());
            if (store)
            {
                if (fs::space(root_).available < report.at("staging_bytes").get<std::uint64_t>())
                {
                    throw Error(9, "NO_SPACE", "安装卷没有足够空间暂存本次变更");
                }
                for (const auto& [name, change] : changes_)
                {
                    if (!change.staged.empty())
                    {
                        CheckPath(change.staged);
                        fs::create_directories(change.staged.parent_path());
                        store->Download("game", files->at(name), change.staged);
                    }
                }
            }
            // 下载期间也可能发生本机更新，不能把旧版未改动文件与新下载的文件混装。
            for (const auto& [path, content] : unchanged_)
            {
                if (ReadContent(path) != content)
                {
                    Changed();
                }
            }
            Transaction tx(db);
            const auto current = save::Load(db, db.File(), scope.installation);
            if (current.game != scope.game || current.edition != scope.edition ||
                current.executable != scope.executable || current.gameRevision != scope.gameRevision ||
                current.revision != scope.revision || current.definition != scope.definition)
            {
                Changed();
            }
            CheckInstallation(db, current);
            for (auto& [name, change] : changes_)
            {
                if (!change.backup.empty())
                {
                    CheckPath(change.backup);
                    fs::create_directories(change.backup.parent_path());
                    PublishNew(change.path, change.backup);
                    change.saved = true;
                    if (ReadContent(change.backup) != change.before)
                    {
                        Changed();
                    }
                }
                if (!change.staged.empty())
                {
                    PrepareParent(change.path.parent_path());
                    PublishNew(change.staged, change.path);
                    change.published = true;
                    if (ReadContent(change.path) != change.after)
                    {
                        Changed();
                    }
                }
            }
            if (!store)
            {
                storage::Detach(db, scope.game, scope.edition, scope.installation);
            }
            else if (!changes_.empty())
            {
                storage::Touch(db, scope.game);
            }
            tx.Commit();
        }
        catch (...)
        {
            Rollback();
            throw;
        }
        Cleanup();
    }

    Json report;

  private:
    fs::path root_, stage_;
    std::map<std::string, Change> changes_;
    std::map<fs::path, Content> unchanged_;
    std::vector<fs::path> created_;

    void PrepareParent(const fs::path& path)
    {
        CheckPath(path);
        if (path != root_ && !fs::exists(path))
        {
            PrepareParent(path.parent_path());
            if (fs::create_directory(path))
            {
                created_.push_back(path);
            }
        }
    }

    void Rollback()
    {
        bool failed = false;
        for (auto it = changes_.rbegin(); it != changes_.rend(); ++it)
        {
            auto& change = it->second;
            try
            {
                if (change.published)
                {
                    if (ReadContent(change.path) != change.after)
                    {
                        Changed();
                    }
                    PublishNew(change.path, change.staged);
                }
                if (change.saved)
                {
                    PublishNew(change.backup, change.path);
                }
            }
            catch (...)
            {
                // 不能替换其他进程新建的同名文件，仍尽量还原其余文件。
                failed = true;
            }
        }
        for (auto it = created_.rbegin(); it != created_.rend(); ++it)
        {
            try
            {
                CheckPath(*it);
                if (fs::is_directory(*it) && fs::is_empty(*it))
                {
                    fs::remove(*it);
                }
            }
            catch (...)
            {
                failed = true;
            }
        }
        if (failed)
        {
            throw Error(9, "GAME_ROLLBACK_REQUIRED", "请保留暂存目录并核对原件：" + Utf8(stage_));
        }
        Cleanup();
    }

    void Cleanup()
    {
        // 只清理本次独占的暂存目录，绝不递归删除用户的安装目录。
        std::error_code error;
        fs::remove_all(stage_, error);
        if (error)
        {
            report["cleanup_pending"] = Utf8(stage_);
        }
    }
};
} // namespace

Json RestoreGame(Database& db, TransferStore& store, const Catalog& catalog, const Json& target,
                 const SyncRequest& request)
{
    if (!catalog.games.contains(request.gameBatch))
    {
        throw Error(3, "BATCH_NOT_FOUND", "未找到所选本体批次");
    }
    const auto scope = save::Load(db, db.File(), request.installation);
    const auto& batch = catalog.games.at(request.gameBatch);
    const auto& files = batch.at("files");
    auto binding = db.Prepare("SELECT 1 FROM sync_bindings WHERE remote_id=? AND edition_id=? "
                              "AND remote_game=? AND remote_edition=?");
    binding.Bind(1, target.at("id").get<std::string>());
    binding.Bind(2, scope.edition);
    binding.Bind(3, batch.at("game_id").get<std::string>());
    binding.Bind(4, batch.at("edition_id").get<std::string>());
    if (!binding.Step())
    {
        throw Error(7, "BINDING_CONFLICT", "该批次不属于本机安装关联的作品和版本");
    }
    binding.Reset();
    save::ScopeLock lock(db.File(), scope.edition);
    CheckInstallation(db, scope);
    FilePlan change(scope);
    auto& report = change.report;
    report["batch"] = request.gameBatch;
    report["remote_id"] = target.at("id");
    report["policy_state"] = target.at("policy_state");
    change.Scan(scope, fs::canonical(db.File()).parent_path(), request.exclude, &files, request.pruneGame);
    report["sync_state"] = report.at("plan");
    report.erase("plan");
    if (!request.preview)
    {
        if (report.at("sync_state") != request.expectedState)
        {
            Changed();
        }
        change.Apply(db, scope, &store, &files);
    }
    report["dry_run"] = request.preview;
    report["transfer"] = store.Counts();
    return report;
}

Json UninstallFiles(Database& db, const UninstallRequest& request)
{
    auto scope = save::Load(db, db.File(), request.installation);
    if (scope.game != request.game || storage::ContainsPrivateData(db, request.game))
    {
        throw Error(3, "INSTALLATION_NOT_FOUND", "作品没有该本机安装实例");
    }
    storage::Find(db, scope.game, request.revision);
    save::ScopeLock lock(db.File(), scope.edition);
    CheckInstallation(db, scope);
    FilePlan change(scope);
    change.Scan(scope, fs::canonical(db.File()).parent_path(), request.exclude);
    if (!request.preview)
    {
        if (change.report.at("plan") != request.plan)
        {
            Changed();
        }
        change.Apply(db, scope);
    }
    change.report["dry_run"] = request.preview;
    return change.report;
}
} // namespace sync

Result<nlohmann::json> Uninstall(const Library& library, const UninstallRequest& request)
{
    if (request.preview == request.confirmed || (!request.preview && request.plan.empty()))
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请先核对要移除的本体文件，再附上预览标识明确确认");
    }
    return save::Apply(library.File(), request.preview ? Access::Read : Access::Write,
                       [&](Database& db)
                       {
                           return sync::UninstallFiles(db, request);
                       });
}
} // namespace atri
