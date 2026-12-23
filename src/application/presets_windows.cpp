#include "application/presets.hpp"
#include "application/steam_manifest.hpp"
#include "application/store.hpp"
#include "core/content.hpp"
#include "core/path.hpp"
#include "platform/windows.hpp"

#include <algorithm>
#include <sodium.h>
#include <wincrypt.h>

namespace atri
{
namespace
{
using Json = LaunchPresets::Json;
namespace fs = std::filesystem;

void Require(bool valid)
{
    if (!valid)
    {
        throw Error(2, "INVALID_PRESET", "请检查方案名称、绝对路径、参数数组、环境和辅助动作");
    }
}

template <class... Names> void Keys(const Json& value, Names... allowed)
{
    Require(value.is_object());
    for (const auto& [key, field] : value.items())
    {
        Require(((key == allowed) || ...));
    }
}

std::string Text(const Json& value)
{
    const auto& text = value.get_ref<const std::string&>();
    Require(text.size() <= 32767 && text.find('\0') == std::string::npos);
    return text;
}

void Path(const std::string& text, bool program)
{
    const auto path = FromUtf8(text).make_preferred();
    const auto root = path.root_name().native();
    Require(path.is_absolute() && root.size() == 2 && root[1] == L':' && iswalpha(root[0]) &&
            (!program || _wcsicmp(path.extension().c_str(), L".exe") == 0));
    for (const auto& part : path.relative_path())
    {
        RequireComponent(Utf8(part));
    }
}

void Arguments(Json& value)
{
    auto& args = value["arguments"];
    if (args.is_null())
    {
        args = Json::array();
    }
    Require(args.is_array());
    for (const auto& arg : args)
    {
        Text(arg);
    }
}

Json Normalize(Json value, bool steam)
{
    Keys(value, "name", "working_directory", "arguments", "environment", "locale_tool", "actions");
    auto name = storage::RequireText(Text(value.at("name")));
    Require(name.size() <= 160 && name.find_first_of("\t\r\n") == std::string::npos);
    value["name"] = name;
    Arguments(value);
    const auto folder = value.contains("working_directory") ? Text(value.at("working_directory")) : "";
    if (!folder.empty())
    {
        Path(folder, false);
    }
    value["working_directory"] = folder;
    auto& env = value["environment"];
    if (env.is_null())
    {
        env = Json::object();
    }
    Require(env.is_object());
    std::set<std::string> names;
    for (const auto& [key, entry] : env.items())
    {
        Require(!key.empty() && key.find_first_of("=\r\n") == std::string::npos &&
                key.find('\0') == std::string::npos && key.size() <= 1024);
        const auto lower = storage::PathKey(FromUtf8(key));
        Require(!lower.starts_with("atribox_") && names.insert(lower).second);
        Text(entry);
    }
    auto& tool = value["locale_tool"];
    if (!tool.is_null())
    {
        Keys(tool, "program", "arguments");
        Path(Text(tool.at("program")), true);
        Arguments(tool);
    }
    if (steam && (!tool.is_null() || !folder.empty() || !env.empty() || !value.at("arguments").empty()))
    {
        throw Error(2, "STEAM_PRESET_UNSUPPORTED", "Steam 协议仅支持辅助动作。自定义启动参数请关联本机 EXE");
    }
    auto& actions = value["actions"];
    if (actions.is_null())
    {
        actions = Json::array();
    }
    Require(actions.is_array() && actions.size() <= 32);
    for (auto& action : actions)
    {
        Keys(action, "phase", "program", "arguments", "wait", "delay_ms", "on_failure", "close_on_exit");
        const auto& phase = action.at("phase");
        Require(phase == "before" || phase == "after" || phase == "exit");
        Path(Text(action.at("program")), true);
        Arguments(action);
        Require((!action.contains("wait") || action.at("wait").is_boolean()) &&
                (!action.contains("close_on_exit") || action.at("close_on_exit").is_boolean()));
        action["wait"] = action.value("wait", false);
        action["close_on_exit"] = action.value("close_on_exit", false);
        Require(!action.at("close_on_exit").get<bool>() ||
                (phase != "exit" && !action.at("wait").get<bool>()));
        action["on_failure"] = action.value("on_failure", "abort");
        Require(action.at("on_failure") == "abort" || action.at("on_failure") == "continue");
        if (!action.contains("delay_ms"))
        {
            action["delay_ms"] = 0;
        }
        const auto& delay = action.at("delay_ms");
        Require(delay.is_number_integer() && delay >= 0 && delay <= 60000);
    }
    if (steam && !actions.empty())
    {
        throw Error(2, "STEAM_PRESET_UNSUPPORTED", "Steam 启动方案暂不支持辅助动作");
    }
    Require(value.dump().size() <= 256 * 1024);
    return value;
}

// 只把审阅摘要交给当前用户的 DPAPI。复制数据库或伪造一个普通哈希不能在另一台机器上授权。
std::string Seal(std::string digest)
{
    auto input = DATA_BLOB(static_cast<DWORD>(digest.size()), reinterpret_cast<BYTE*>(digest.data()));
    auto output = DATA_BLOB();
    if (!CryptProtectData(&input, L"AtriBox", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
    {
        throw Error(5, "PRESET_TRUST_FAILED", "无法保存当前 Windows 用户的审阅结果");
    }
    std::unique_ptr<void, decltype(&LocalFree)> memory(output.pbData, LocalFree);
    std::string hex(output.cbData * 2 + 1, '\0');
    sodium_bin2hex(hex.data(), hex.size(), output.pbData, output.cbData);
    hex.pop_back();
    return hex;
}

bool Approved(const std::string& hex, const std::string& digest)
{
    if (hex.empty() || hex.size() > 16384 || hex.size() % 2)
    {
        return false;
    }
    std::vector<BYTE> bytes(hex.size() / 2);
    auto input = DATA_BLOB(static_cast<DWORD>(bytes.size()), bytes.data());
    auto output = DATA_BLOB();
    if (sodium_hex2bin(bytes.data(), bytes.size(), hex.data(), hex.size(), nullptr, nullptr, nullptr) ||
        !CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
    {
        return false;
    }
    std::unique_ptr<void, decltype(&LocalFree)> memory(output.pbData, LocalFree);
    return digest == std::string_view(reinterpret_cast<char*>(output.pbData), output.cbData);
}

Json Context(Database& db, const std::string& installation,
             std::optional<std::int64_t> revision = std::nullopt)
{
    auto row = db.Prepare(R"sql(
        SELECT g.id,g.revision,i.default_preset,i.last_preset,i.executable,s.app_id
        FROM local_installations i JOIN editions e ON i.edition_id=e.id JOIN accessible_games g ON e.game_id=g.id
        LEFT JOIN steam_apps s ON i.id=s.installation_id WHERE i.id=? AND g.deleted_at IS NULL
    )sql");
    row.Bind(1, installation);
    if (!row.Step())
    {
        throw Error(3, "INSTALLATION_NOT_FOUND", "找不到安装实例");
    }
    if (revision && row.Number(1) != *revision)
    {
        throw Error(7, "REVISION_CONFLICT", "作品已变更，请重新读取并确认");
    }
    Json info;
    info["game_id"] = row.Text(0);
    info["installation_id"] = installation;
    info["revision"] = row.Number(1);
    info["default_preset"] = row.Text(2);
    info["last_preset"] = row.Text(3);
    info["executable"] = row.Text(4);
    info["steam_app_id"] = row.Text(5);
    return info;
}

void VerifyFiles(Json& info)
{
    const auto& definition = info.at("definition");
    auto& files = info["files"] = Json::object();
    const auto check = [&](const Json& item, bool tool)
    {
        const auto key = item.at("program").get<std::string>();
        const auto path = FromUtf8(key).make_preferred();
        if (GetDriveTypeW(path.root_path().c_str()) == DRIVE_REMOTE)
        {
            throw Error(2, "INVALID_PRESET", "请选择本机磁盘上的程序");
        }
        CheckPath(path);
        if (!fs::is_regular_file(path) || fs::canonical(path) != path)
        {
            if (tool)
            {
                throw Error(3, "LOCALE_TOOL_NOT_FOUND", "找不到转区程序，请重新选择本机 EXE 或移除转区工具");
            }
            throw Error(3, "ACTION_NOT_FOUND", "找不到辅助程序，请重新选择本机 EXE 或移除动作");
        }
        if (!files.contains(key))
        {
            files[key] = HashFile(path).digest;
        }
    };
    if (!definition.at("locale_tool").is_null())
    {
        auto tool = definition.at("locale_tool");
        tool["program"] = Utf8(FromUtf8(tool.at("program").get<std::string>()).make_preferred());
        check(tool, true);
    }
    for (auto action : definition.at("actions"))
    {
        action["program"] = Utf8(FromUtf8(action.at("program").get<std::string>()).make_preferred());
        check(action, false);
    }
}

void Review(Database& db, Json& info, const std::string& id)
{
    auto query =
        db.Prepare("SELECT definition,approval FROM launch_presets WHERE installation_id=? AND id=?");
    query.Bind(1, info.at("installation_id").get<std::string>());
    query.Bind(2, id);
    if (!query.Step())
    {
        throw Error(3, "PRESET_NOT_FOUND", "找不到该安装实例的启动方案");
    }
    info["id"] = id;
    info["definition"] = Normalize(Json::parse(query.Text(0)), info.at("steam_app_id") != "");
    info["trusted"] = false;
    try
    {
        VerifyFiles(info);
        info["game_program"] = HashFile(FromUtf8(info.at("executable"))).digest;
    }
    catch (const Error& e)
    {
        info["error"] = e.code;
        info["message"] = e.message;
        return;
    }
    auto binding = info;
    binding.erase("revision");
    binding.erase("default_preset");
    binding.erase("last_preset");
    binding["database"] = storage::PathKey(fs::canonical(db.File()));
    const auto review = Digest(binding.dump());
    info["review"] = review;
    info["trusted"] = Approved(query.Text(1), review);
}

template <class Operation> Result<Json> Apply(const fs::path& file, Access mode, Operation operation)
{
    try
    {
        return storage::Invoke(file, mode,
                               [&](Database& db)
                               {
                                   Transaction tx(db, mode);
                                   Json result = operation(db);
                                   if (mode == Access::Write)
                                   {
                                       storage::Touch(db, result.at("game_id").get<std::string>());
                                       result["revision"] = result.at("revision").get<std::int64_t>() + 1;
                                       tx.Commit();
                                   }
                                   return result;
                               });
    }
    catch (const Json::exception&)
    {
        return Error(2, "INVALID_PRESET", "启动方案缺少必要字段或类型不符");
    }
}
} // namespace

Result<LaunchPresets::Json> LaunchPresets::List() const
{
    return Apply(file_, Access::Read,
                 [&](Database& db)
                 {
                     auto result = Context(db, installation_);
                     auto& presets = result["presets"] = Json::array();
                     auto rows = db.Prepare(
                         "SELECT id,name FROM launch_presets WHERE installation_id=? ORDER BY name");
                     rows.Bind(1, installation_);
                     while (rows.Step())
                     {
                         Json row;
                         row["id"] = rows.Text(0);
                         row["name"] = rows.Text(1);
                         presets.push_back(std::move(row));
                     }
                     return result;
                 });
}

Result<LaunchPresets::Json> LaunchPresets::Show(const std::string& id) const
{
    return Apply(file_, Access::Read,
                 [&](Database& db)
                 {
                     auto result = Context(db, installation_);
                     // 桌面审阅、启动预览和确认时的复查都先验证清单，再读取程序指纹。
                     steam::CheckInstalled(FromUtf8(result.at("executable")), result.at("steam_app_id"));
                     const auto selected = id.empty() ? result.at("default_preset").get<std::string>() : id;
                     result["id"] = selected;
                     if (selected == "direct")
                     {
                         result["trusted"] = true;
                         result["name"] = "直接启动";
                         result["review"] =
                             Digest(storage::PathKey(fs::canonical(db.File())) + "\n" + installation_ +
                                    "\ndirect\n" + HashFile(FromUtf8(result.at("executable"))).digest);
                     }
                     else
                     {
                         Review(db, result, selected);
                         auto name =
                             db.Prepare("SELECT name FROM launch_presets WHERE installation_id=? AND id=?");
                         name.Bind(1, installation_);
                         name.Bind(2, selected);
                         if (name.Step())
                         {
                             result["name"] = name.Text(0);
                         }
                     }
                     return result;
                 });
}

Result<LaunchPresets::Json> LaunchPresets::Import(const Json& definition, std::int64_t revision,
                                                  const std::string& replace) const
{
    return Apply(
        file_, Access::Write,
        [&](Database& db)
        {
            auto result = Context(db, installation_, revision);
            const auto preset = Normalize(definition, result.at("steam_app_id") != "");
            auto duplicate =
                db.Prepare("SELECT 1 FROM launch_presets WHERE installation_id=? AND name=? AND id<>?");
            duplicate.Bind(1, installation_);
            duplicate.Bind(2, preset.at("name").get<std::string>());
            duplicate.Bind(3, replace);
            if (duplicate.Step())
            {
                throw Error(7, "PRESET_EXISTS", "方案名已存在，请更名或明确选择要替换的方案");
            }
            if (!replace.empty())
            {
                auto exists = db.Prepare("SELECT 1 FROM launch_presets WHERE id=? AND installation_id=?");
                exists.Bind(1, replace);
                exists.Bind(2, installation_);
                if (!exists.Step())
                {
                    throw Error(3, "PRESET_NOT_FOUND", "找不到要替换的方案");
                }
            }
            const auto id = replace.empty() ? NewId() : replace;
            auto write = db.Prepare(
                replace.empty()
                    ? "INSERT INTO launch_presets(definition,installation_id,id) VALUES(?,?,?)"
                    : "UPDATE launch_presets SET definition=?,approval='' WHERE installation_id=? AND id=?");
            write.Bind(1, preset.dump());
            write.Bind(2, installation_);
            write.Bind(3, id);
            write.Step();
            if (!db.Changes())
            {
                throw Error(3, "PRESET_NOT_FOUND", "找不到要替换的方案");
            }
            result["id"] = id;
            result["trusted"] = false;
            return result;
        });
}

Result<LaunchPresets::Json> LaunchPresets::Change(PresetChange action, const std::string& id,
                                                  std::int64_t revision, const std::string& review) const
{
    return Apply(
        file_, Access::Write,
        [&](Database& db)
        {
            auto result = Context(db, installation_, revision);
            const bool trust = action == PresetChange::Trust;
            const bool select = action == PresetChange::SetDefault;
            if (trust || (select && id != "direct"))
            {
                auto checked = result;
                Review(db, checked, id);
                if (checked.contains("error"))
                {
                    throw Error(3, checked.at("error"), checked.at("message"));
                }
                if (trust && checked.at("review") != review)
                {
                    throw Error(7, "PLAN_CHANGED", "方案或程序已变化，请重新审阅");
                }
                if (select && !checked.at("trusted").get<bool>())
                {
                    throw Error(6, "PRESET_REVIEW_REQUIRED", "设为默认前请先审阅并信任该方案");
                }
            }
            auto write =
                db.Prepare(select ? "UPDATE installations SET default_preset=?1 WHERE id=?2"
                           : action == PresetChange::Remove
                               ? "DELETE FROM launch_presets WHERE id=?1 AND installation_id=?2"
                               : "UPDATE launch_presets SET approval=?3 WHERE id=?1 AND installation_id=?2");
            write.Bind(1, id);
            write.Bind(2, installation_);
            if (!select && action != PresetChange::Remove)
            {
                write.Bind(3, trust ? Seal(review) : "");
            }
            write.Step();
            if (!db.Changes())
            {
                throw Error(3, "PRESET_NOT_FOUND", "找不到该安装实例的方案");
            }
            if (!select && !trust)
            {
                auto clear = db.Prepare(
                    "UPDATE installations SET default_preset=CASE WHEN default_preset=?1 THEN 'direct' ELSE "
                    "default_preset END, "
                    "last_preset=CASE WHEN last_preset=?1 AND ?2 THEN '' ELSE last_preset END WHERE id=?3");
                clear.Bind(1, id);
                clear.Bind(2, action == PresetChange::Remove || action == PresetChange::Revoke);
                clear.Bind(3, installation_);
                clear.Step();
            }
            auto summary = Context(db, installation_);
            summary["id"] = id;
            return summary;
        });
}
} // namespace atri
