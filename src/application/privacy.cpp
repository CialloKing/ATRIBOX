#include "application/privacy.hpp"
#include "application/save_internal.hpp"

#include <array>
#include <sodium.h>

namespace atri
{
namespace
{
using Json = Sync::Json;

void Verify(Database& db, const std::string& password, bool first, bool preview)
{
    if (sodium_init() < 0 || password.empty() || password.find('\0') != std::string::npos)
    {
        throw Error(5, "UNLOCK_REQUIRED", "需要本机隐私口令");
    }
    auto query = db.Prepare("SELECT verifier FROM privacy");
    if (query.Step())
    {
        if (crypto_pwhash_str_verify(query.Text(0).c_str(), password.data(), password.size()) != 0)
        {
            throw Error(5, "UNLOCK_FAILED", "隐私口令错误");
        }
        return;
    }
    if (!first)
    {
        throw Error(5, "PRIVACY_NOT_CONFIGURED", "首次隐藏作品时设置口令");
    }
    if (password.size() < 8)
    {
        throw Error(2, "WEAK_PASSWORD", "新口令至少需要 8 个 UTF-8 字节");
    }
    if (!preview)
    {
        std::array<char, crypto_pwhash_STRBYTES> encoded;
        if (crypto_pwhash_str(encoded.data(), password.data(), password.size(),
                              crypto_pwhash_OPSLIMIT_INTERACTIVE, crypto_pwhash_MEMLIMIT_INTERACTIVE) != 0)
        {
            throw Error(1, "UNLOCK_FAILED", "无法保存口令验证信息");
        }
        auto insert = db.Prepare("INSERT INTO privacy(singleton,verifier) VALUES(1,?)");
        insert.Bind(1, encoded.data());
        insert.Step();
    }
}

Json Describe(Database& db, const Game& game)
{
    Json result;
    result["id"] = game.id;
    result["title"] = game.title;
    result["revision"] = game.revision;
    auto& programs = result["installations"] = Json::array();
    for (const auto& edition : game.editions)
    {
        for (const auto& installed : edition.installations)
        {
            Json item;
            item["id"] = installed.id;
            item["executable"] = installed.executable;
            programs.push_back(item);
        }
    }
    auto& targets = result["remotes"] = Json::array();
    auto rows = db.Prepare(R"sql(
        SELECT name,EXISTS(SELECT 1 FROM sync_bindings b JOIN editions e ON e.id=b.edition_id
                            WHERE b.remote_id=r.id AND e.game_id=?1),
                    EXISTS(SELECT 1 FROM private_sync p WHERE p.game_id=?1 AND p.remote_id=r.id)
        FROM remotes r ORDER BY name
    )sql");
    rows.Bind(1, game.id);
    while (rows.Step())
    {
        Json item;
        item["name"] = rows.Text(0);
        item["linked"] = rows.Number(1) != 0;
        item["allowed"] = rows.Number(2) != 0;
        targets.push_back(item);
    }
    result["remote_history_deleted"] = false;
    return result;
}
} // namespace

Result<std::int64_t> PrivacyGeneration(const std::filesystem::path& file)
{
    return storage::Invoke(file, Access::Read,
                           [](Database& db)
                           {
                               auto row = db.Prepare("SELECT generation FROM privacy");
                               return row.Step() ? row.Number(0) : std::int64_t(0);
                           });
}

Result<Sync::Json> Privacy(const std::filesystem::path& file, const PrivacyRequest& request,
                           const std::string& password)
{
    const auto& action = request.action;
    const bool hide = action == "hide";
    const bool transfer = action == "sync";
    if (!hide && action != "list" && action != "unhide" && action != "allow" && action != "deny" && !transfer)
    {
        return Error(2, "INVALID_ARGUMENT", "未知隐私操作");
    }
    const bool write = action != "list" && !transfer && !request.preview;
    if (write && !request.confirmed)
    {
        return Error(6, "CONFIRMATION_REQUIRED", "请确认隐私变更。远端已有副本不会删除");
    }
    // 仅在此调用范围内读取隐藏行，绝不切换整个应用的访问状态。
    storage::LocalProcessing local(file);
    auto result = storage::Invoke(
        file, write ? Access::Write : Access::Read,
        [&](Database& db) -> Json
        {
            Transaction tx(db, write ? Access::Write : Access::Read);
            Verify(db, password, hide, request.preview);
            if (action == "list")
            {
                auto list = Json::array();
                auto games =
                    db.Prepare("SELECT id FROM games WHERE hidden=1 AND deleted_at IS NULL ORDER BY title");
                while (games.Step())
                {
                    list.push_back(Describe(db, storage::Find(db, games.Text(0))));
                }
                return list;
            }
            auto game = storage::Find(db, storage::RequireText(request.game), request.revision);
            auto row = db.Prepare("SELECT hidden FROM games WHERE id=?");
            row.Bind(1, game.id);
            if (!row.Step() || (row.Number(0) != 0) == hide)
            {
                throw Error(7, "PRIVACY_STATE_CHANGED", "请重新读取作品的隐私状态");
            }
            if (transfer)
            {
                const auto scope = save::Load(db, file, request.installation, false);
                if (scope.game != game.id)
                {
                    throw Error(5, "PERMISSION_DENIED", "安装实例不属于该作品");
                }
                return nullptr;
            }
            if (!write)
            {
                auto preview = Describe(db, game);
                preview["first_use"] = !db.Prepare("SELECT 1 FROM privacy").Step();
                return preview;
            }
            // 旧的同步预览或正在进行的首次绑定都不能跨过隐私变更。
            std::vector<std::unique_ptr<save::ScopeLock>> locks;
            auto remotes = db.Prepare("SELECT id FROM remotes ORDER BY id");
            while (remotes.Step())
            {
                locks.push_back(std::make_unique<save::ScopeLock>(file, "remote-" + remotes.Text(0)));
            }
            if (hide || action == "unhide")
            {
                auto edit = db.Prepare("UPDATE games SET hidden=? WHERE id=?");
                edit.Bind(1, hide);
                edit.Bind(2, game.id);
                edit.Step();
                auto clear = db.Prepare("DELETE FROM private_sync WHERE game_id=?");
                clear.Bind(1, game.id);
                clear.Step();
                if (hide)
                {
                    db.Execute("UPDATE privacy SET generation=generation+1");
                    db.Execute("UPDATE transfers SET automatic=0 WHERE installation_id IN private_ids");
                    auto revoke =
                        db.Prepare("UPDATE grants SET revoked=1 WHERE json_extract(scope,'$.game')=?");
                    revoke.Bind(1, game.id);
                    revoke.Step();
                }
            }
            else
            {
                auto target = db.Prepare("SELECT id FROM remotes WHERE name=?");
                target.Bind(1, request.remote);
                if (!target.Step())
                {
                    throw Error(3, "REMOTE_NOT_FOUND", "找不到同步目标");
                }
                auto edit = db.Prepare(action == "allow"
                                           ? "INSERT OR IGNORE INTO private_sync VALUES(?,?)"
                                           : "DELETE FROM private_sync WHERE game_id=? AND remote_id=?");
                edit.Bind(1, game.id);
                edit.Bind(2, target.Text(0));
                edit.Step();
            }
            storage::Touch(db, game.id);
            ++game.revision;
            auto data = Describe(db, game);
            data["hidden"] = action != "unhide";
            tx.Commit();
            return data;
        });
    if (!transfer || std::holds_alternative<Error>(result))
    {
        return result;
    }
    SyncRequest sync;
    sync.remote = request.remote;
    sync.installation = request.installation;
    sync.confirmed = request.confirmed;
    sync.preview = request.preview;
    sync.privateRevision = request.revision;
    return Sync(file).Run(sync);
}
} // namespace atri
