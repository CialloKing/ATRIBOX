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
        SELECT executable,1 FROM installations WHERE id<>?1
        UNION ALL SELECT executable,0 FROM tracked_programs WHERE installation_id<>?1
        UNION ALL SELECT location,0 FROM remotes WHERE kind IN ('local','smb','git')
        UNION ALL SELECT json_extract(options,'$.key_file'),0 FROM remotes
                  WHERE json_type(options,'$.key_file')='text'
        UNION ALL SELECT json_extract(j.value,'$.path'),0 FROM save_rules r,json_each(r.definition,'$.roots') j
                  WHERE r.installation_id<>?1 AND json_extract(j.value,'$.base')='absolute'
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
    fs::path path;
    fs::path backup;
    Content before;
    bool saved = false;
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
        report["remove"] = Json::array();
        report["protected"] = Json::object();
        report["remove_bytes"] = 0;
    }

    void Scan(const save::Scope& scope, const fs::path& profile, const std::vector<std::string>& exclude)
    {
        SyncRequest selection;
        selection.preview = true;
        selection.exclude = exclude;
        Json revision, result;
        const auto local = SelectGameFiles(scope, profile, nullptr, selection, revision, result);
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
        std::uint64_t removed = 0;
        for (const auto& [name, path] : local)
        {
            auto& change = changes_[name];
            change.path = path;
            change.backup = Below(stage_, "old/" + name);
            change.before = ReadContent(path);
            state["current"][name] = change.before.digest;
            report["remove"].push_back(name);
            removed += change.before.size;
        }
        report["remove_bytes"] = removed;
        report["plan"] = Digest(report.dump() + state.dump());
    }

    void Apply(Database& db, const save::Scope& scope)
    {
        // 原件先在安装卷上改名。数据库提交之前不删除任何原件，失败时按相反顺序复原。
        if (!fs::create_directory(stage_))
        {
            throw Error(9, "DESTINATION_EXISTS", "无法独占本体暂存目录");
        }
        try
        {
            WriteNew(Below(stage_, "plan.json"), report.dump());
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
                fs::create_directories(change.backup.parent_path());
                PublishNew(change.path, change.backup);
                change.saved = true;
                if (ReadContent(change.backup) != change.before)
                {
                    Changed();
                }
            }
            storage::Detach(db, scope.game, scope.edition, scope.installation);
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

    void Rollback()
    {
        bool failed = false;
        for (auto it = changes_.rbegin(); it != changes_.rend(); ++it)
        {
            auto& change = it->second;
            try
            {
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
