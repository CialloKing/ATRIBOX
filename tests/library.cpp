#include "application/library.hpp"
#include "application/accounts.hpp"
#include "application/automation.hpp"
#include "application/backups.hpp"
#include "application/batch_edit.hpp"
#include "application/batch_metadata.hpp"
#include "application/collections.hpp"
#include "application/discovery.hpp"
#include "application/journal.hpp"
#include "application/launch.hpp"
#include "application/oauth.hpp"
#include "application/presets.hpp"
#include "application/privacy.hpp"
#include "application/recognition.hpp"
#include "application/saves.hpp"
#include "application/sessions.hpp"
#include "application/sources.hpp"
#include "application/statistics.hpp"
#include "application/sync.hpp"
#include "application/worker.hpp"
#include "core/content.hpp"
#include "core/path.hpp"
#include "database/database.hpp"
#ifdef _WIN32
#include "platform/process.hpp"
#include "platform/windows.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace atri;
using Json = nlohmann::json;

namespace
{
void Require(bool condition, const std::string& reason)
{
    if (!condition)
    {
        throw std::runtime_error(reason);
    }
}

template <class T> T Value(Result<T> result)
{
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw std::runtime_error(error->code + " " + error->message);
    }
    return std::get<T>(std::move(result));
}

#ifdef _WIN32
fs::path testExecutable;

void CopyExecutable(const fs::path& target)
{
    fs::create_directories(target.parent_path());
    fs::copy_file(testExecutable, target, fs::copy_options::overwrite_existing);
}

Json WaitDocument(const fs::path& file)
{
    for (int i = 0; i < 120; ++i)
    {
        if (fs::is_regular_file(file))
        {
            std::ifstream input(file, std::ios::binary);
            const auto value = Json::parse(input, nullptr, false);
            if (!value.is_discarded())
            {
                return value;
            }
        }
        Sleep(25);
    }
    throw std::runtime_error("controlled process did not write " + Utf8(file));
}

std::int64_t Revision(const Library& library, const std::string& id)
{
    return Value(library.Show(id)).revision;
}

struct WorkerStop
{
    fs::path file;
    ~WorkerStop()
    {
        ControlWorker(file, WorkerAction::Stop);
    }
};

void CheckPresets(const fs::path& root)
{
    Library library(root / "atri.db");
    WorkerStop stop{library.File()};
    const auto gamePath = root / "game" / "atribox-game.exe";
    const auto localePath = root / "tools" / u8"locale runner.exe";
    const auto actionPath = root / "actions" / u8"辅助 工具.exe";
    const auto helperPath = root / "managed" / "helper.exe";
    const auto preexistingPath = root / "outside" / "helper.exe";
    for (const auto& path : {gamePath, localePath, actionPath, helperPath, preexistingPath})
    {
        CopyExecutable(path);
    }
    const auto work = root / u8"工作 目录";
    fs::create_directories(work);
    const auto gameLog = root / u8"游戏 结果.json";
    const auto localeLog = root / "locale.json";
    const auto beforeLog = root / "before.json";
    const auto afterLog = root / "after.json";
    const auto exitLog = root / "exit.json";
    const auto managedLog = root / "managed.json";
    const auto preexistingLog = root / "preexisting.json";
    const auto game = Value(library.Add("方案", "本机", gamePath));
    const auto installation = game.editions.front().installations.front().id;
    LaunchPresets presets(library, installation);

    const auto existing = Value(StartProcess(
        preexistingPath, {"--fixture", Utf8(preexistingLog), "--sleep-ms", "30000"}, {}, {}, false));
    const auto helper = [&](const fs::path& program, const fs::path& output, bool wait, bool close,
                            int delay = 0, std::string failure = "abort", std::string phase = "before")
    {
        return LaunchPresets::Json{
            {"phase", std::move(phase)},
            {"program", Utf8(program)},
            {"arguments", close ? Json::array({"--fixture", Utf8(output), "--sleep-ms", "30000"})
                                : Json::array({"--fixture", Utf8(output)})},
            {"wait", wait},
            {"delay_ms", delay},
            {"on_failure", std::move(failure)},
            {"close_on_exit", close}};
    };

    LaunchPresets::Json definition;
    definition["name"] = "日文";
    definition["working_directory"] = Utf8(work);
    definition["arguments"] = {"--fixture", Utf8(gameLog), "two words", "東京", "a\"b", "--sleep-ms", "350"};
    definition["environment"] = {{"GAME_TEST_VALUE", "非 ASCII 环境"}};
    definition["locale_tool"] = {{"program", Utf8(localePath)},
                                 {"arguments", {"--fixture", Utf8(localeLog)}}};
    auto continueAction = helper(actionPath, root / "continue.json", true, false, 0, "continue");
    continueAction["arguments"].push_back("--exit-code");
    continueAction["arguments"].push_back("7");
    definition["actions"] = {continueAction,
                             helper(actionPath, beforeLog, true, false),
                             helper(actionPath, afterLog, true, false, 1000, "abort", "after"),
                             helper(helperPath, managedLog, false, true),
                             {{"phase", "exit"},
                              {"program", Utf8(actionPath)},
                              {"arguments", {"--fixture", Utf8(exitLog)}},
                              {"wait", true},
                              {"delay_ms", 0},
                              {"on_failure", "continue"},
                              {"close_on_exit", false}}};
    const auto originalToolDigest = HashFile(localePath).digest;
    const auto id = Value(presets.Import(definition, Revision(library, game.id))).at("id").get<std::string>();
    const auto initial = Value(presets.Show(id));
    Require(!initial.at("trusted"), "imported preset was trusted automatically");
    Value(presets.Change(PresetChange::Trust, id, Revision(library, game.id), initial.at("review")));
    Value(presets.Change(PresetChange::SetDefault, id, Revision(library, game.id)));
    Require(Value(presets.Show("")).at("id") == id && Value(presets.Show(id)).at("trusted"),
            "default selection or trust persistence");

    LaunchRequest request;
    request.installation_id = installation;
    request.expected_revision = Revision(library, game.id);
    request.preview = true;
    const auto preview = Value(Launch(library, game.id, request));
    Require(preview.preset_id == id && Value(library.Show(game.id, preview.revision)).status == "unplayed",
            "preview must resolve the default preset without starting play");
    request.preview = false;
    request.confirmed = true;
    request.preset_id = preview.preset_id;
    request.preset_review = preview.preset_review;
    const auto launched = Value(Launch(library, game.id, request));
    Require(launched.pid && launched.revision == preview.revision + 1 &&
                Value(library.Show(game.id, launched.revision)).status == "playing",
            "confirmed launch must mark the game playing exactly once");

    const auto gameResult = WaitDocument(gameLog);
    const auto expectedArgs =
        Json::array({"--fixture", Utf8(gameLog), "two words", "東京", "a\"b", "--sleep-ms", "350"});
    Require(gameResult.at("arguments") == expectedArgs &&
                gameResult.at("directory") == Utf8(fs::canonical(work)) &&
                gameResult.at("environment") == "非 ASCII 环境",
            "arguments, working directory or environment changed across CreateProcessW");
    const auto localeResult = WaitDocument(localeLog);
    Require(localeResult.at("arguments").at(0) == "--fixture" &&
                localeResult.at("arguments").at(2) == Utf8(gamePath) &&
                localeResult.at("arguments").at(3) == "--fixture" &&
                localeResult.at("arguments").at(5) == "two words" &&
                localeResult.at("arguments").at(6) == "東京" && localeResult.at("arguments").at(7) == "a\"b",
            "locale tool lost argument boundaries");
    WaitDocument(root / "continue.json");
    const auto before = WaitDocument(beforeLog);
    const auto after = WaitDocument(afterLog);
    Require(before.at("created").get<std::uint64_t>() < gameResult.at("created").get<std::uint64_t>() &&
                gameResult.at("created").get<std::uint64_t>() < after.at("created").get<std::uint64_t>(),
            "before and after actions ran out of order");
    const auto managed = WaitDocument(managedLog);
    WaitDocument(exitLog);
    const ProcessIdentity localeIdentity(localeResult.at("pid").get<std::uint32_t>(),
                                         localeResult.at("created").get<std::uint64_t>());
    for (int i = 0; i < 120 && ProcessMatches(localeIdentity); ++i)
    {
        Sleep(25);
    }
    Require(!ProcessMatches(localeIdentity), "locale tool did not finish its child");
    const ProcessIdentity managedIdentity(managed.at("pid").get<std::uint32_t>(),
                                          managed.at("created").get<std::uint64_t>());
    for (int i = 0; i < 120 && ProcessMatches(managedIdentity); ++i)
    {
        Sleep(50);
    }
    Require(!ProcessMatches(managedIdentity), "this launch's auxiliary process was not closed");
    Require(ProcessMatches(existing.process), "pre-existing same-name helper was closed");
    StopProcess(existing.process);

    ScanOptions scan;
    scan.root = gamePath.parent_path();
    std::ofstream(scan.root / "game.exe") << "fixture";
    Value(library.Add("同目录", "默认版", scan.root / "game.exe"));
    Require(Value(Discover(library, scan)).candidates.at(0).installation_id == installation,
            "rescan ignored the installation with a successful launch");

    const auto originalGameDigest = HashFile(gamePath).digest;
    LaunchPresets::Json tamperDefinition;
    tamperDefinition["name"] = "前置动作修改游戏程序";
    tamperDefinition["actions"] = Json::array({{{"phase", "before"},
                                                {"program", Utf8(testExecutable)},
                                                {"arguments", Json::array({"--rewrite", Utf8(gamePath)})},
                                                {"wait", true},
                                                {"delay_ms", 0},
                                                {"on_failure", "abort"},
                                                {"close_on_exit", false}}});
    const auto tamperId =
        Value(presets.Import(tamperDefinition, Revision(library, game.id))).at("id").get<std::string>();
    const auto tamperReview = Value(presets.Show(tamperId));
    Value(
        presets.Change(PresetChange::Trust, tamperId, Revision(library, game.id), tamperReview.at("review")));
    LaunchRequest tamperRequest;
    tamperRequest.installation_id = installation;
    tamperRequest.expected_revision = Revision(library, game.id);
    tamperRequest.confirmed = true;
    tamperRequest.preset_id = tamperId;
    tamperRequest.preset_review = tamperReview.at("review").get<std::string>();
    const auto tamperedLaunch = Launch(library, game.id, tamperRequest);
    Require(std::get_if<Error>(&tamperedLaunch) && std::get<Error>(tamperedLaunch).code == "PRESET_CHANGED" &&
                HashFile(gamePath).digest != originalGameDigest,
            "a before action changed the reviewed game executable without blocking launch");
    CopyExecutable(gamePath);

    auto abortDefinition = definition;
    abortDefinition["name"] = "失败时停止";
    abortDefinition["arguments"][1] = Utf8(root / "aborted-game.json");
    auto abortAction = helper(actionPath, root / "abort.json", true, false);
    abortAction["arguments"].push_back("--exit-code");
    abortAction["arguments"].push_back("9");
    abortDefinition["actions"] = Json::array();
    abortDefinition["actions"].push_back(abortAction);
    const auto abortImport = presets.Import(abortDefinition, Revision(library, game.id));
    if (const auto* error = std::get_if<Error>(&abortImport))
    {
        throw std::runtime_error("abort import: " + error->code + " " + error->message);
    }
    const auto abortId = std::get<LaunchPresets::Json>(abortImport).at("id").get<std::string>();
    const auto abortReviewResult = presets.Show(abortId);
    if (const auto* error = std::get_if<Error>(&abortReviewResult))
    {
        throw std::runtime_error("abort show: " + error->code + " " + error->message);
    }
    const auto abortReview = std::get<LaunchPresets::Json>(abortReviewResult);
    const auto trustAbort =
        presets.Change(PresetChange::Trust, abortId, Revision(library, game.id), abortReview.at("review"));
    if (const auto* error = std::get_if<Error>(&trustAbort))
    {
        throw std::runtime_error("abort trust: " + error->code + " " + error->message);
    }
    request.expected_revision = Revision(library, game.id);
    request.preview = true;
    request.preset_id = abortId;
    const auto abortPlan = Value(Launch(library, game.id, request));
    request.preview = false;
    request.preset_review = abortPlan.preset_review;
    const auto aborted = Launch(library, game.id, request);
    Require(std::get_if<Error>(&aborted) && std::get<Error>(aborted).code == "ACTION_FAILED" &&
                !fs::exists(root / "aborted-game.json"),
            "abort policy allowed the game to start");

    const auto afterFailureGame = root / "after-failure-game.json";
    const auto afterFailureHelper = root / "after-failure-helper.json";
    LaunchPresets::Json afterFailureDefinition;
    afterFailureDefinition["name"] = "启动后失败清理";
    afterFailureDefinition["arguments"] =
        Json::array({"--fixture", Utf8(afterFailureGame), "--sleep-ms", "350"});
    auto managedBeforeFailure = helper(helperPath, afterFailureHelper, false, true);
    auto failAfterLaunch =
        helper(actionPath, root / "after-failure-action.json", true, false, 0, "abort", "after");
    failAfterLaunch["arguments"].push_back("--exit-code");
    failAfterLaunch["arguments"].push_back("9");
    afterFailureDefinition["actions"] = Json::array({managedBeforeFailure, failAfterLaunch});
    const auto afterFailureId =
        Value(presets.Import(afterFailureDefinition, Revision(library, game.id))).at("id").get<std::string>();
    const auto afterFailureReview = Value(presets.Show(afterFailureId));
    Value(presets.Change(PresetChange::Trust, afterFailureId, Revision(library, game.id),
                         afterFailureReview.at("review")));
    request.installation_id = installation;
    request.expected_revision = Revision(library, game.id);
    request.preview = true;
    request.preset_id = afterFailureId;
    const auto afterFailurePlan = Value(Launch(library, game.id, request));
    request.preview = false;
    request.preset_review = afterFailurePlan.preset_review;
    const auto afterFailureLaunch = Launch(library, game.id, request);
    const auto afterFailureGameResult = WaitDocument(afterFailureGame);
    Require(std::get_if<Error>(&afterFailureLaunch) &&
                std::get<Error>(afterFailureLaunch).code == "ACTION_FAILED" &&
                afterFailureGameResult.at("arguments").size() > 1,
            "after-action failure did not report the running game");
    const auto managedAfterFailure = WaitDocument(afterFailureHelper);
    const ProcessIdentity managedAfterFailureIdentity(managedAfterFailure.at("pid").get<std::uint32_t>(),
                                                      managedAfterFailure.at("created").get<std::uint64_t>());
    for (int i = 0; i < 120 && ProcessMatches(managedAfterFailureIdentity); ++i)
    {
        Sleep(50);
    }
    Require(!ProcessMatches(managedAfterFailureIdentity),
            "after-action failure left a managed pre-launch helper running");

    const auto revision = Revision(library, game.id);
    {
        std::ofstream replaced(localePath, std::ios::binary | std::ios::trunc);
        replaced << "replaced";
    }
    Require(HashFile(localePath).digest != originalToolDigest, "test did not replace the locale tool bytes");
    const auto changedReview = Value(presets.Show(id));
    const auto retrust = presets.Change(PresetChange::Trust, id, revision, initial.at("review"));
    const auto* retrustError = std::get_if<Error>(&retrust);
    Require(!changedReview.at("trusted") && retrustError && retrustError->code == "PLAN_CHANGED",
            "changed locale program retained prior trust: " +
                (retrustError ? retrustError->code : "unexpected success"));
    request.expected_revision = Revision(library, game.id);
    request.preset_id = id;
    request.preset_review.clear();
    Require(std::get<Error>(Launch(library, game.id, request)).code == "PRESET_UNTRUSTED",
            "changed locale program remained launchable");
    fs::remove(localePath);
    const auto missingTool = Launch(library, game.id, request);
    Require(std::get_if<Error>(&missingTool) && std::get<Error>(missingTool).code == "LOCALE_TOOL_NOT_FOUND",
            "missing locale tool did not return a corrective error");
    Value(presets.Change(PresetChange::Revoke, id, Revision(library, game.id)));
    const auto fallback = Value(presets.Show(""));
    const auto selections = Value(presets.List());
    Require(fallback.at("id") == "direct" && selections.at("last_preset") == "",
            "revoking the selected preset did not restore direct launch");

    const auto steamGame = Value(library.Add("Steam动作限制", "默认版", helperPath, "480"));
    const auto& steamInstallation = steamGame.editions.front().installations.front().id;
    const LaunchPresets steamPresets(library, steamInstallation);
    LaunchPresets::Json steamDefinition;
    steamDefinition["name"] = "不支持的动作";
    steamDefinition["actions"] = Json::array({helper(actionPath, root / "steam-action.json", true, false)});
    const auto steamImport = steamPresets.Import(steamDefinition, steamGame.revision);
    Require(std::get_if<Error>(&steamImport) &&
                std::get<Error>(steamImport).code == "STEAM_PRESET_UNSUPPORTED",
            "Steam preset accepted unsupported auxiliary actions");
}

void RestoreSnapshot(const Saves& saves, const std::string& installation, const std::string& id)
{
    RestoreRequest request;
    request.installation = installation;
    request.snapshot = id;
    request.preview = true;
    request.plan = Value(saves.Restore(request)).at("plan");
    request.preview = false;
    request.confirmed = true;
    Value(saves.Restore(request));
}

void CheckSaveMonitor(const fs::path& root)
{
    const auto dir = root / "monitor";
    const auto program = dir / "game" / "start.exe";
    const auto user = dir / u8"模拟用户";
    const auto folder = user / "LocalLow" / "Vendor" / "Title" / "SaveData";
    const auto slot = folder / "slot01" / "state.bin";
    CopyExecutable(program);
    fs::create_directories(slot.parent_path());
    fs::create_directories(user / "NVIDIA Corporation" / "DXCache");
    const Library library(user / "profile" / "atri.db");
    const auto game = Value(library.Add("监控", "本机", program));
    const auto installation = game.editions.front().installations.front().id;
    const Saves saves(library.File());
    const auto baseline = Value(saves.Observe(installation)).at("observation");
    Playtime sessions(library.File());
    std::stop_source stop;
    const auto child = Value(StartProcess(
        program, {"--save", Utf8(slot), Utf8(user / "profile" / "private.sav")}, dir, {}, false));
    const auto ready = [&]
    {
        // 监控先就绪，后台发现首次运行后再把作品改为游玩中。
        const auto& edition = game.editions.front().id;
        Value(sessions.Sample({{edition, {"27:100"}}}, 1000, false, {{edition, installation}}));
        std::ofstream(dir / "unrelated.sav") << "other process";
        std::ofstream(dir / "go") << "ready";
    };
    auto result = saves.Monitor(installation, game.revision, {}, stop.get_token(), ready);
    const auto* error = std::get_if<Error>(&result);
    const bool fallback = error && error->code == "FILE_TRACE_DENIED";
    if (fallback)
    {
        std::cerr << "ETW unavailable for this user. Testing directory notifications.\n";
        result = saves.Monitor(installation, game.revision, {user}, stop.get_token(),
                               [&]
                               {
                                   std::ofstream(user / "browser.log") << "unrelated";
                                   ready();
                               });
    }
    if (std::holds_alternative<Error>(result))
    {
        StopProcess(child.process);
    }
    const auto report = Value(std::move(result));
    Value(sessions.Sample({}, 2000, true));
    const auto revision = report.at("revision").get<std::int64_t>();
    Require(revision == game.revision + 1 &&
                Value(saves.Observe(installation, baseline)).at("revision") == revision &&
                std::get<Error>(saves.MonitorPlan(installation, game.revision)).code == "OBSERVATION_CHANGED",
            "first launch interrupted save detection or allowed a stale request");
    const auto& candidates = report.at("candidates");
    const auto& directories = report.at("directories");
    Require(!ProcessMatches(child.process) && candidates.size() == 2 &&
                candidates.front().at("source") == (fallback ? "directory" : "process") &&
                candidates.front().at("root").at("kind") == "file" && directories.size() == 1 &&
                directories.front().at("location") == Utf8(folder) &&
                directories.front().at("changed_files") == 2 &&
                directories.front().at("root").at("kind") == "directory" &&
                directories.front().at("root").at("base") == "absolute" &&
                Value(saves.Rules(installation)).at("rules").is_null(),
            "external save monitor " + report.dump());
    stop.request_stop();
    Require(std::get<Error>(saves.Monitor(installation, revision, {user}, stop.get_token(), ready)).code ==
                "CANCELLED",
            "monitor cancellation");
    // 测试入口不允许申请 UAC。有规则的自动请求应在联系辅助程序之前直接跳过。
    const auto request = saves.RequestMonitor(installation, revision, true);
    Require(std::get<Error>(request).code == "FILE_TRACE_UNAVAILABLE", "monitor outside desktop");
    Json rules;
    rules["schema_version"] = 1;
    rules["roots"] = Json::array({directories.front().at("root")});
    const auto configured = Value(saves.Configure(installation, rules, revision, false, true));
    Require(!Value(saves.RequestMonitor(installation, configured.at("revision"), true)) &&
                std::get<Error>(saves.Observe(installation, baseline)).code == "OBSERVATION_CHANGED",
            "confirmed save rules should invalidate old observations and skip elevation");
    // 误选整个目录后，重新监控仍要能选回其中一个文件，且监控本身不能修改已保存的范围。
    const auto retry = dir / "retry";
    fs::create_directories(retry);
    const auto second = Value(StartProcess(
        program, {"--save", Utf8(slot), Utf8(user / "profile" / "private.sav")}, retry, {}, false));
    const auto review = Value(saves.Monitor(installation, configured.at("revision"), {user}, {},
                                            [&]
                                            {
                                                std::ofstream(retry / "go") << "ready";
                                            }));
    Require(!ProcessMatches(second.process) && review.at("candidates").size() == 2 &&
                review.at("directories").at(0).at("location") == Utf8(folder) &&
                Value(saves.Rules(installation)).at("rules") == configured.at("rules"),
            "manual monitoring excluded previously configured saves");
    const auto next = folder / "slot02" / "state.bin";
    fs::create_directories(next.parent_path());
    std::ofstream(next) << "second";
    const auto snapshot = Value(saves.Backup(installation));
    std::ofstream(next) << "overwritten";
    RestoreSnapshot(saves, installation, snapshot.at("id"));
    std::string restored;
    std::ifstream(next) >> restored;
    Require(restored == "second" && Value(saves.PreviewBackup(installation)).at("count") == 3,
            "folder backup missed a later slot");
}

int Fixture(int argc, wchar_t** wideArgv)
{
    std::vector<std::string> converted;
    converted.reserve(argc);
    for (int i = 0; i < argc; ++i)
    {
        converted.push_back(Utf8(fs::path(wideArgv[i])));
    }
    const auto arg = [&](int index) -> const std::string&
    {
        return converted.at(static_cast<std::size_t>(index));
    };
    if (argc == 4 && arg(1) == "--save")
    {
        for (int i = 0; i < 250; ++i)
        {
            if (fs::exists("go"))
            {
                const auto slot = FromUtf8(arg(2));
                std::ofstream(slot) << "first";
                std::ofstream(slot) << "updated";
                std::ofstream(slot.parent_path().parent_path() / "index.dat") << "slots";
                std::ofstream(FromUtf8(arg(3))) << "private";
                std::ofstream(FromUtf8(arg(3)).parent_path().parent_path() / "NVIDIA Corporation" /
                              "DXCache" / "driver.bin")
                    << "shader";
                return 0;
            }
            Sleep(20);
        }
        return 93;
    }
    if (argc == 3 && arg(1) == "--rewrite")
    {
        std::ofstream output(FromUtf8(arg(2)), std::ios::binary | std::ios::trunc);
        output << "changed by controlled fixture";
        return output ? 0 : 92;
    }
    if (argc < 3 || arg(1) != "--fixture")
    {
        return -1;
    }
    Json result;
    auto args = Json::array();
    for (int i = 1; i < argc; ++i)
    {
        args.push_back(arg(i));
    }
    result["arguments"] = std::move(args);
    result["pid"] = GetCurrentProcessId();
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
    {
        return 90;
    }
    result["created"] = (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
    std::wstring current(32768, L'\0');
    const auto size = GetCurrentDirectoryW(static_cast<DWORD>(current.size()), current.data());
    if (!size || size >= current.size())
    {
        return 91;
    }
    result["directory"] = Utf8(current.substr(0, size));
    std::wstring environment(32768, L'\0');
    const auto length = GetEnvironmentVariableW(L"GAME_TEST_VALUE", environment.data(),
                                                static_cast<DWORD>(environment.size()));
    result["environment"] = length && length < environment.size() ? Utf8(environment.substr(0, length)) : "";
    {
        std::ofstream output(FromUtf8(arg(2)), std::ios::binary);
        output << result.dump();
    }
    for (int i = 3; i + 1 < argc; ++i)
    {
        if (arg(i) == "--sleep-ms")
        {
            Sleep(static_cast<DWORD>(std::stoi(arg(i + 1))));
        }
        if (arg(i) == "--exit-code")
        {
            return std::stoi(arg(i + 1));
        }
    }
    if (argc > 3 && FromUtf8(arg(3)).extension() == ".exe")
    {
        std::vector<std::string> childArguments;
        for (int i = 4; i < argc; ++i)
        {
            childArguments.push_back(arg(i));
        }
        const auto child = StartProcess(FromUtf8(arg(3)), childArguments, fs::current_path(), {}, true);
        if (const auto* error = std::get_if<Error>(&child))
        {
            return error->exit_code;
        }
        return *std::get<ProcessResult>(child).exit_code;
    }
    return 0;
}
#endif

void CheckDiscovery(const fs::path& root)
{
    const Library library(root / "discovery.db");
    ScanOptions scan;
    const auto folder = root / "ATRI";
    scan.root = folder;
    fs::create_directory(folder);
    // clang-format off
    constexpr const char* utilities[] =
    {
        "UnityCrashHandler64.exe", "CrashReportClient.exe", "unins000.exe",
        "VC_redist.x64.exe", "DXSETUP.exe", "setup.exe", "游戏设置.exe", "ATRI汉化补丁.exe"
    };
    constexpr const char* alternatives[] =
    {
        "Launcher.exe", "LEProc.exe", "ATRI_x64.exe", "Chapter2.exe", "ATRI_FD.exe", "cn.exe",
        "转区启动.exe", "ATRI_原版.exe"
    };
    // clang-format on
    for (const auto* tool : utilities)
    {
        std::ofstream(folder / FromUtf8(tool)) << "fixture";
    }
    const auto skipped = Value(Discover(library, scan));
    Require(skipped.candidates.empty() && skipped.skip_reasons.at(Utf8(folder)) == "no_valid_program",
            "tools-only folder");
    scan.include_tools = true;
    const auto tools = Value(Discover(library, scan)).candidates.at(0);
    Require(tools.programs.size() == std::size(utilities) && tools.requires_selection &&
                Value(DiscoverGame(library, folder, folder / "setup.exe")).candidates.at(0).auxiliary,
            "tools must remain available for explicit selection only");
    scan.include_tools = false;
    std::ofstream(folder / "ATRI.exe") << "fixture";
    const auto only = Value(Discover(library, scan)).candidates.at(0);
    Require(!only.requires_selection && only.programs.size() == 1 && only.executable.ends_with("ATRI.exe"),
            "maintenance tools blocked the game");
    std::ofstream(folder / "Other.exe") << "fixture";
    fs::create_directory(folder / "ATRI_Data");
    const auto single = Value(DiscoverGame(library, folder)).candidates;
    Require(single.size() == 2 && !single.front().requires_selection && single.front().engine == "Unity" &&
                !single.front().suggested_titles.empty() && single.back().suggested_titles.empty(),
            "recognize only the preselected game");
    for (const auto* alternate : alternatives)
    {
        const auto path = folder / FromUtf8(alternate);
        std::ofstream(path) << "fixture";
        Require(Value(Discover(library, scan)).candidates.at(0).requires_selection,
                "missed alternative launch program");
        fs::remove(path);
    }
    std::ofstream(folder / u8"星の空.exe") << "fixture";
    std::ofstream(folder / u8"星空.exe") << "fixture";
    std::ofstream(folder / "setup_CHS.exe") << "fixture";
    std::ofstream(folder / "ATRI_Data/game_CHS.exe") << "fixture";
    const auto chinese = Value(DiscoverGame(library, folder, {}, true)).candidates.front();
    Require(!chinese.requires_selection && chinese.executable.ends_with("星空.exe") &&
                !chinese.suggested_titles.empty(),
            "prefer the Chinese filename over the original, utilities and subfolders");
    std::ofstream(folder / u8"汉化启动.exe") << "fixture";
    Require(Value(DiscoverGame(library, folder)).candidates.front().requires_selection,
            "ambiguous Chinese launchers");
    std::ofstream(folder / "ATRIcHs64.exe") << "fixture";
    const auto chs = Value(Discover(library, scan)).candidates.front();
    Require(!chs.requires_selection && chs.executable.ends_with("ATRIcHs64.exe"),
            "prefer an explicit CHS marker over Han characters");
    std::ofstream(folder / "ATRI_CHS32.exe") << "fixture";
    Require(Value(DiscoverGame(library, folder)).candidates.front().requires_selection,
            "ambiguous CHS launchers");
    const auto engine = root / "engine";
    scan.root = engine;
    fs::create_directory(engine);
    fs::create_directory(engine / "steam_api.dll");
    std::ofstream(engine / "Game.exe") << "fixture";
    std::ofstream(engine / "Other.exe") << "fixture";
    std::ofstream(engine / "UnityPlayer.dll") << "fixture";
    Require(Value(Discover(library, scan)).candidates.at(0).requires_selection, "shared DLL chose an exe");
    std::ofstream(engine / "Game.ini") << "fixture";
    const auto rpg = Value(Discover(library, scan)).candidates.at(0);
    Require(rpg.engine == "RPG Maker" && rpg.edition == "默认版" && !rpg.requires_selection &&
                rpg.executable.ends_with("Game.exe") && !fs::exists(library.File()),
            "paired engine detection must be read-only");
    scan.root = root / "Games";
    const auto story = scan.root / u8"[20240601] 星空 2 FD【星光汉化组】 v1.2";
    fs::create_directories(story / "bin");
    std::ofstream(story / "project_CHS.exe") << "fixture";
    std::ofstream(story / "bin/start.exe") << "fixture";
    const auto shallow = Value(Discover(library, scan)).candidates;
    Require(shallow.size() == 1 && shallow.front().title == "星空 2 FD" &&
                shallow.front().executable.ends_with("project_CHS.exe"),
            "library scan should prefer cleaned directory titles and default to depth one");
    scan.depth = 2;
    const auto deep = Value(Discover(library, scan)).candidates;
    Require(deep.size() == 2 && deep[0].title == deep[1].title &&
                SuggestScanTitles(story / "bin/start.exe", {}, scan.root).at(0) == "星空 2 FD",
            "scan and search should agree for generic subdirectories");
}

void CheckLibrary(const fs::path& root)
{
    const auto file = root / "atri.db";
    const auto program = root / u8"星空 游戏.exe";
    std::ofstream(program) << "game-data";
    Library library(file);
    Require(Value(library.List()).empty(), "empty profile");
    YearFilter emptyYear;
    emptyYear.year = 2026;
    const auto emptyReport = Value(Statistics(library, emptyYear));
    Require(emptyReport.at("seconds") == 0 && emptyReport.at("ranking").empty() &&
                emptyReport.at("days").is_object() && !fs::exists(file),
            "empty annual report");
    Require(std::get<Error>(library.Remove("missing", 1, true, false)).exit_code == 3 && !fs::exists(file),
            "preview created database");
    const auto folder = root / u8"[20231224] 星空 2 FD【星光汉化组】 v1.2";
    fs::create_directory(folder);
    std::ofstream(folder / "game.exe") << "fixture";
    ScanOptions scan;
    scan.root = folder / "game.exe";
    const auto game = Value(Discover(library, scan)).candidates.at(0);
    Require(game.title == "星空 2 FD" && game.edition == "汉化版" && !fs::exists(file), "local detection");
    const auto bin = folder / "bin";
    fs::create_directory(bin);
    std::ofstream(bin / "start.exe") << "fixture";
    std::ofstream(folder / "unins000.exe") << "fixture";
    const auto choices = Value(DiscoverGame(library, folder)).candidates;
    Require(choices.size() == 1 && choices.front().executable == game.executable &&
                !choices.front().requires_selection && !choices.front().suggested_titles.empty(),
            "nested programs must not compete with the root game");
    Require(std::get<Error>(DiscoverGame(library, folder, program)).code == "INVALID_SCAN_ROOT",
            "executable outside game folder");
    const auto batch = Value(DiscoverGames(library, {folder, scan.root, root / "missing.exe", program}));
    Require(batch.candidates.size() == 2 && batch.skipped.size() == 2 &&
                batch.candidates.front().suggested_titles == choices.front().suggested_titles &&
                batch.candidates.front().programs.size() == 1 &&
                batch.candidates.back().executable == Utf8(fs::canonical(program)),
            "multi-select must respect game boundaries and isolate failures");
    const auto chosen = Value(DiscoverGame(library, folder, bin / "start.exe")).candidates.at(0);
    Require(chosen.executable == Utf8(fs::canonical(bin / "start.exe")) && chosen.title == game.title &&
                chosen.edition == game.edition && !chosen.suggested_titles.empty(),
            "nested game folder");
    const auto localized = folder / u8"星光_CHS.exe";
    const auto terms = SuggestTitles(localized, root / "Starry Sky.lnk", folder);
    Require(terms == std::vector<std::string>({"星空 2 FD", "星光", "Starry Sky"}) &&
                SuggestScanTitles(localized) == SuggestTitles(localized, localized, folder) &&
                SuggestTitles(folder / u8"汉化启动.exe", {}, folder).size() == 1,
            "prefer cleaned Chinese folder and executable titles, omit generic launchers");
    Require(SuggestTitles(root / u8"Starry Sky【星光汉化组】" / u8"星空.exe", {}).front() == "星空" &&
                SuggestTitles(root / "ATRI" / "ATRIcHs64.exe", {}) == std::vector<std::string>({"ATRI"}),
            "classify after cleanup and deduplicate attached CHS markers");
    Subjects matches(2);
    matches[0].fields["original"] = "星空 2";
    matches[1].fields["aliases"] = "星空\n星空2-fd";
    Require(UniqueTitleMatch(matches, game.title) == 1, "sequel alias");
    matches[0].fields["name_cn"] = game.title;
    Require(!UniqueTitleMatch(matches, game.title), "ambiguous names");
    const auto first = Value(library.Add("星空_100%", "汉化版", program));
    Require(first.editions.at(0).installations.size() == 1, "missing installation");
    Require(std::get<Error>(library.Add("duplicate", "同一程序", program)).exit_code == 7, "duplicate path");
    const auto second = Value(library.Add(first.title));
    Require(first.id != second.id && Value(Library(file).List()).size() == 2, "rollback or persistence");
    Require(Value(library.List("空_100%")).size() == 2 && Value(library.List("空%")).empty(),
            "literal search");

    const auto other = root / "other.exe";
    std::ofstream(other) << "other";
    Require(std::get<Error>(library.Install(second.id, "新版", program, 1)).code == "INSTALLATION_EXISTS",
            "installation reassigned");
    const auto installed = Value(library.Install(second.id, second.editions.front().name, other, 1));
    Require(installed.revision == 2 && installed.editions.size() == 1 &&
                installed.editions.front().id == second.editions.front().id &&
                installed.editions.front().installations.size() == 1,
            "existing edition not reused");

    GameChanges edit;
    edit.expected_revision = first.revision;
    edit.status = "playing";
    const auto pending = Value(library.PreviewUpdate(first.id, edit));
    Require(pending.current.status == "unplayed" && pending.status == "playing" &&
                Value(library.Show(first.id)).revision == 1,
            "update preview modified game");
    const auto changed = Value(library.Update(first.id, edit));
    Require(std::get<Error>(library.PreviewUpdate(first.id, edit)).exit_code == 7, "stale preview");
    Require(changed.revision == 2 && Value(library.Show(second.id)).status == "unplayed", "title isolation");
#ifdef _WIN32
    LaunchRequest launch;
    launch.preview = true;
    const auto plan = Value(Launch(library, first.id, launch));
    Require(!plan.pid && plan.revision == 2, "unexpected launch");
    launch.installation_id = plan.installation.id;
    launch.preview = false;
    launch.expected_revision = 2;
    Require(std::get<Error>(Launch(library, first.id, launch)).exit_code == 6, "unconfirmed launch");
    launch.confirmed = true;
    Require(std::get<Error>(Launch(library, second.id, launch)).code == "INSTALLATION_NOT_FOUND",
            "foreign installation");
    launch.expected_revision = 1;
    Require(std::get<Error>(Launch(library, first.id, launch)).exit_code == 7, "stale launch");
#endif
    Require(std::get<Error>(library.Update(first.id, edit)).exit_code == 7, "stale revision");
    Value(library.Remove(first.id, 2, true, false));
    Require(std::get<Error>(library.Remove(first.id, 2, false, false)).exit_code == 6, "missing approval");
    Require(Value(library.List("", "playing")).size() == 1, "preview mutated data");
    Value(library.Remove(first.id, 2, false, true));
    Require(std::get<Error>(library.Show(first.id)).exit_code == 3, "removed title visible");
    std::string payload;
    std::ifstream(program) >> payload;
    Require(payload == "game-data", "program modified");
    Require(std::get<Error>(library.Install(second.id, "原版", program, 1)).exit_code == 7, "stale install");
    Require(Value(library.Install(second.id, "原版", program, 2)).editions.size() == 2, "new edition");
    const std::string vndbToken = "ybnd-rfg8e-jkmcp-qxot-1uwis-za345-h769";
    Require(accounts::ValidToken(accounts::Service::Vndb, vndbToken) &&
                accounts::ValidToken(accounts::Service::Vndb, "ybndrfg8ejkmcpqxot1uwisza345h769") &&
                !accounts::ValidToken(accounts::Service::Vndb, vndbToken + "\n") &&
                !accounts::ValidToken(accounts::Service::Bangumi, vndbToken),
            "VNDB token format and provider isolation");
    const auto next = Value(oauth::Begin(oauth::Site::NextMoe, "test-client", 45678));
    const auto hikari = Value(oauth::Begin(oauth::Site::Hikarinagi, "test-client", 23481));
    Require(next.redirect == "http://127.0.0.1:45678/callback/nextmoe" &&
                hikari.redirect == "http://127.0.0.1:23481/callback/hikarinagi" &&
                next.url.starts_with("https://account.nextmoe.com/api/v1/oauth/authorize?") &&
                hikari.url.starts_with("https://id.hikarinagi.org/oidc/auth?prompt=consent&") &&
                hikari.url.find("offline_access") != hikari.url.npos && next.state != hikari.state &&
                next.verifier.size() == 43 && next.url.find("code_challenge_method=S256") != next.url.npos &&
                next.url.find(next.verifier) == next.url.npos &&
                std::holds_alternative<Error>(oauth::Begin(oauth::Site::Hikarinagi, "test", 45678)),
            "public OAuth client and PKCE");
    std::stop_source cancelled;
    cancelled.request_stop();
    Require(std::get<Error>(oauth::Complete(next, hikari.state, "code", cancelled.get_token())).code ==
                    "OAUTH_CALLBACK" &&
                std::get<Error>(oauth::Complete(next, next.state, "code", cancelled.get_token())).code ==
                    "CANCELLED",
            "ignore mismatched and cancelled OAuth callbacks");
    std::set<std::string> keys;
    keys.emplace("manual");
    keys.emplace("merged");
    for (const auto& provider : MetadataSources())
    {
        Require(*provider.key && *provider.name && keys.emplace(provider.key).second &&
                    ValidExternalId(provider.key, provider.example) &&
                    !ValidExternalId(provider.key, std::string(provider.example) + "?other=1"),
                "provider ID contract");
    }
    Require(!ValidExternalId("vndb", "42") && !ValidExternalId("steam", "042") &&
                !ValidExternalId("vndb", "r42") && !ValidExternalId("vndb-release", "v42") &&
                !ValidExternalId("vndb-release", "r042") && ValidExternalId("dlsite", "RJ01114656") &&
                !ValidExternalId("dlsite", "VJ00/042") && ValidExternalId("touchgal", "Tg123ABC") &&
                !ValidExternalId("touchgal", "abc/1234") && !ValidExternalId("unknown", "42") &&
                std::get<Error>(FetchCover("https://lain.bgm.tv.invalid/pic/cover/a")).code ==
                    "UNSUPPORTED_IMAGE_SOURCE",
            "untrusted metadata source");
    Require(ValidPortraitUrl("https://t.vndb.org/ch/42/42.jpg") &&
                !ValidPortraitUrl("https://t.vndb.org/ch/42/../42.jpg") &&
                !ValidPortraitUrl("https://t.vndb.org/ch/42/42.jpg?token=1") &&
                std::get<Error>(FetchPortrait("https://t.vndb.org.invalid/ch/42/42.jpg")).code ==
                    "UNSUPPORTED_IMAGE_SOURCE",
            "portrait source restrictions");
    Require(TitleQuery("bangumi", "1234") == "title:1234" && TitleQuery("vndb", "1234") == "1234" &&
                TitleQuery("bangumi", "title:1234") == "title:title:1234" &&
                ParseExternalId("bangumi", "https://bgm.tv/subject/42/?from=test#summary") == "42" &&
                ParseExternalId("bangumi", "http://Bangumi.tv/subject/42") == "42" &&
                ParseExternalId("bangumi", "chii.in/subject/42") == "42" &&
                ParseExternalId("bangumi", "https://bgm.tv.invalid/subject/42").empty() &&
                ParseExternalId("bangumi", "https://bgm.tv/subject/42/ep").empty() &&
                ParseExternalId("steam", "https://bgm.tv/subject/42").empty() &&
                !ValidExternalId("bangumi", "https://bgm.tv/subject/42"),
            "Bangumi links are input only");
    Subject subject("bangumi", "42");
    subject.fields["description"] = "原简介";
    subject.fields["aliases"] = "STARS";
    subject.fields["developer"] = "A\nB\n A";
    const auto more = Value(library.Add(first.title));
    Require(std::get<Error>(library.ApplySubject(second.id, subject, 3, false)).exit_code == 6,
            "unconfirmed link");
    Value(library.ApplySubject(second.id, subject, 3, true));
    Require(std::get<Error>(library.ApplySubject(more.id, subject, 1, true)).code == "BINDING_CONFLICT" &&
                Value(library.List("stars")).size() == 1,
            "ambiguous link");
    Require(std::get<Error>(library.Add("冲突", "原版", scan.root, "", subject)).code == "BINDING_CONFLICT" &&
                Value(library.List("冲突")).empty(),
            "partial import");
    Require(Value(library.List("xingkong")).size() == 2 && Value(library.List("ＸＫ")).size() == 2 &&
                Value(library.List("ＳＴＡＲＳ")).at(0).id == second.id &&
                Value(library.List("42")).at(0).id == second.id,
            "offline title and ID queries");
    LibraryView related;
    related.exact_title = true;
    const auto byTitle = [&](const std::string& title)
    {
        return Value(library.List(title, "", "", "", related));
    };
    Require(byTitle("ＳＴＡＲＳ").at(0).id == second.id && byTitle("Star").empty() && byTitle("42").empty() &&
                byTitle("A").empty() && byTitle(second.id).empty(),
            "only full titles and aliases identify related games");
    const auto traditional = Value(library.Add("體驗版"));
    Value(library.EditField(traditional.id, "original", "シュタインズ・ゲート", 1));
    Value(library.EditField(traditional.id, "aliases", "ファンタジー\nマッチャ", 2));
    const auto simplified = Value(library.Add("学園"));
    const auto chained = Value(library.Add("薴"));
    const auto hiragana = Value(library.Add("さくらのうた"));
    Value(library.Add("乾"));
    Require(Value(library.List("体验版")).front().id == traditional.id &&
                Value(library.List("學園")).front().id == simplified.id &&
                Value(library.List("苎")).front().id == chained.id && Value(library.List("干")).empty() &&
                Value(library.List("shutainzugeeto")).front().id == traditional.id &&
                Value(library.List("stinzgt")).front().id == traditional.id &&
                Value(library.List("fantajii")).front().id == traditional.id &&
                Value(library.List("matcha")).front().id == traditional.id &&
                Value(library.List("sakuranouta")).front().id == hiragana.id,
            "traditional, simplified, and Japanese romanized title queries");
    Subject steam("steam", "1230140");
    steam.fields["original"] = game.title;
    const auto imported = Value(library.Add("自定标题", game.edition, scan.root, "", steam));
    Require(imported.title == "自定标题" &&
                imported.editions.front().installations.front().steam_app_id.empty() &&
                Value(library.GetMetadata(imported.id)).fields.at("original").value == game.title,
            "linked import changed local identity or launch permissions");
    const auto remaining = Value(DiscoverGame(library, folder, {}, true)).candidates;
    Require(remaining.size() == 2 && remaining.front().requires_selection && remaining.front().nested &&
                remaining.front().suggested_titles.empty() && remaining.back().auxiliary,
            "subfolders and utilities must remain available only for manual selection");
    std::ofstream(folder / "alternate_CHS.exe") << "fixture";
    scan.root = folder;
    const auto grouped = Value(Discover(library, scan)).candidates;
    Require(grouped.size() == 2 && grouped[0].programs.size() == 2 && !grouped[0].requires_selection &&
                grouped[0].executable == game.executable && !grouped[0].installation_id.empty() &&
                grouped[1].programs.size() == 1 && grouped[1].executable == chosen.executable,
            "scan by parent folder and prefer the registered program");
    Value(library.EditField(second.id, "description", "自己的简介", 4));
    subject.fields["description"] = "新简介";
    subject.fields["aliases"] = "";
    const auto refreshed = Value(library.ApplySubject(second.id, subject, 5, true));
    Require(refreshed.fields.at("description").value == "自己的简介" &&
                refreshed.fields.at("aliases").value == "STARS" &&
                Value(library.ApplySubject(second.id, subject, 6, true)).revision == 6,
            "refresh lost data");
    Subject supplement("cngal", "91");
    supplement.fields["description"] = "补充简介";
    supplement.fields["characters"] = "角色";
    supplement.fields["developer"] = "A\nB\n A";
    const auto linked = Value(library.ApplySubject(second.id, supplement, 6, true));
    LibraryView byDeveloper;
    byDeveloper.developer = "A";
    const auto groups = Value(library.Developers());
    Require(groups.size() == 2 && groups.at("A").size() == 1 && groups.at("B").contains(second.id) &&
                Value(library.List("stars", "", "", "", byDeveloper)).size() == 1 &&
                Value(library.Developers(more.id)).empty(),
            "developer grouping or scope");
    Require(linked.fields.at("description").locked && linked.fields.at("characters").source == "cngal" &&
                linked.external_ids.size() == 2,
            "source fallback or lock");
    const auto unlocked = Value(library.EditField(second.id, "description", std::nullopt, linked.revision));
    Require(unlocked.fields.at("description").value == "新简介" &&
                unlocked.alternatives.at("description").at("cngal") == "补充简介",
            "unlock lost source priority or alternatives");
#ifdef _WIN32
    LaunchRequest preview;
    preview.preview = true;
    Require(std::get<Error>(Launch(library, second.id, preview)).exit_code == 4, "ambiguous launch");
#endif
}
void CheckSteam(const fs::path& root)
{
    Library library(root / "steam.db");
    const auto main = root / "main" / "steamapps";
    const auto extra = root / "extra" / "steamapps";
    const auto folder = extra / "common" / "story";
    const auto exe = folder / "bin" / "start.exe";
    const auto localized = extra / "common" / u8"星空【星光汉化组】" / "bin" / "Star.exe";
    Require(SuggestScanTitles(localized, "Starry Sky") ==
                std::vector<std::string>({"星空", "Starry Sky", "Star"}),
            "Steam search should use the game folder and preserve the manifest title");
    fs::create_directories(main);
    fs::create_directories(exe.parent_path());
    std::ofstream(exe) << "fixture";
    std::ofstream(folder / "other.exe") << "fixture";
    std::ofstream(main / "libraryfolders.vdf")
        << R"("libraryfolders" { "1" { "path" )" << Json(Utf8(extra.parent_path())).dump() << " } }";
    const auto manifest = extra / "appmanifest_42.acf";
    std::ofstream(manifest) << R"("AppState" { "appid" "42" "installdir" "story" "StateFlags" "4" })";
    ScanOptions scan;
    scan.root = main;
    scan.steam = true;
    Require(Value(Discover(library, scan)).candidates.empty(), "Steam scan exceeded selected root");
    scan.all_steam_libraries = true;
    const auto first = Value(Discover(library, scan)).candidates;
    Require(first.size() == 1 && first.front().programs.size() == 2 && !fs::exists(library.File()),
            "Steam programs must be grouped by AppID without writes");
    const auto client = extra.parent_path();
    fs::create_directories(client / "config");
    std::ofstream(client / "config" / "loginusers.vdf")
        << R"("users" { "76561197960265731" { "MostRecent" "1" } })";
    const auto config = client / "userdata" / "3" / "config";
    fs::create_directories(config);
    fs::create_directories(client / "userdata" / "7");
    std::ofstream(config / "localconfig.vdf")
        << R"("UserLocalConfigStore" { "Software" { "Valve" { "Steam" { "apps" {)"
        << R"("42" { "Playtime2wks" "4" "Playtime" "125" } "43" { "Playtime" "888" })"
        << R"(} "depots" { "42" { "Playtime" "999" } } } } } })";
    const auto game = Value(library.Add("renamed", "edition", exe, "42"));
    Playtime clock(library.File());
    YearFilter filter;
    filter.year = 2026;
    const auto overview = Value(Overview(
        library, filter, std::chrono::sys_days(std::chrono::year(2026) / std::chrono::January / 1), 7));
    Require(game.play_seconds == 7500 && game.status == "unplayed" && game.last_played.empty() &&
                overview.total == 7500 && overview.daily.empty() && Value(clock.List()).empty() &&
                Value(library.GetMetadata(game.id)).alternatives.empty(),
            "Steam history should add only lifetime playtime for the selected account");
#ifdef _WIN32
    LaunchRequest preview;
    preview.preview = true;
    Require(Value(Launch(library, game.id, preview)).installation.steam_app_id == "42", "Steam launch plan");
    const Saves saves(library.File());
    const auto& installation = game.editions.front().installations.front().id;
    Require(!Value(saves.RequestMonitor(installation, game.revision, true)) &&
                Value(saves.MonitorPlan(installation, game.revision)).is_object(),
            "Steam should skip automatic monitoring and keep manual detection available");
    fs::remove(manifest);
    Require(std::get<Error>(Launch(library, game.id, preview)).code == "STEAM_APP_UNAVAILABLE",
            "Steam launch after uninstall with leftover files");
    std::ofstream(manifest) << R"("AppState" { "appid" "42" "installdir" "story" "StateFlags" "4" })";
#endif
    fs::remove(exe);
    const auto moved = Value(Discover(library, scan)).candidates.at(0);
    Require(moved.Registered() && moved.installation_id.empty() && moved.steam_games.at(0) == game.id &&
                moved.steam_installations.at(0) == game.editions.at(0).installations.at(0).id,
            "Steam rescan lost binding when the executable moved");
    ProcessGroups active;
    active[game.editions.front().id].insert("27:100");
    Value(clock.Sample(active, 1000));
    Value(clock.Sample(ProcessGroups(), 31000));
    Value(library.Install(game.id, "edition", folder / "other.exe", std::nullopt, "42"));
    Require(Value(library.Show(game.id)).play_seconds == 7530 &&
                Value(library.List("", "", "", "", LibraryView("-play_seconds"))).front().play_seconds ==
                    7530,
            "Steam reimport double counted history or replaced local playtime");
    const auto direct = Value(Library(root / "manual.db").Add("manual", "edition", folder / "other.exe"));
    Require(direct.play_seconds == 7500 && direct.editions.front().installations.front().steam_app_id.empty(),
            "Steam time lookup changed manual launch mode");
#ifdef _WIN32
    const Saves manual(root / "manual.db");
    const auto& directId = direct.editions.front().installations.front().id;
    Require(!Value(manual.RequestMonitor(directId, direct.revision, true)),
            "a direct launch with a unique Steam manifest should skip elevation");
#endif
    fs::remove(client / "config" / "loginusers.vdf");
    const Library shared(root / "shared.db");
    Require(!Value(shared.Add("shared", "edition", folder / "other.exe", "42")).play_seconds,
            "ambiguous Steam account should not block import or mix users");
}

void CheckSyncedMetadata(const fs::path& root)
{
    const Library sender(root / "sender" / "atri.db"), viewer(root / "viewer" / "atri.db");
    const auto folder = root / "target";
    fs::create_directory(folder);
    RemoteOptions options;
    options.kind = "local";
    options.scope = "sessions";
    const Sync upload(sender.File()), download(viewer.File());
    options.direction = "upload";
    Value(upload.Add("shared", Utf8(folder), 3, true, options));
    options.direction = "download";
    Value(download.Add("shared", Utf8(folder), 3, true, options));
    const auto game = Value(sender.Add("本地标题", "初版", "", "", Subject("nextmoe", "12")));
    std::ofstream(root / "edition.exe") << "test";
    Value(sender.Install(game.id, "新版", root / "edition.exe", game.revision));
    Playtime clock(sender.File());
    ProcessGroups active;
    active[game.editions.front().id].insert("27:100");
    Value(clock.Sample(active, 1000));
    Value(clock.Sample(ProcessGroups(), 8000));
    SyncRequest run;
    run.remote = "shared";
    run.selection = "all";
    run.confirmed = true;
    Value(upload.Run(run));
    run.preview = true;
    run.confirmed = false;
    Require(Value(download.Run(run)).at("metadata_sources") == Json::array({"nextmoe"}), "sync sources");
    Require(PendingMetadata(sender).empty() && PendingMetadata(viewer).empty(), "preview queued metadata");
    run.preview = false;
    run.confirmed = true;
    Value(download.Run(run));
    const auto imported = Value(viewer.Show(game.id));
    Value(viewer.EditField(game.id, "description", "手填", imported.revision));
    MetadataRequests requests;
    int calls = 0;
    requests.search = {};
    requests.fetch = [&](const auto& site, const auto& id) -> Result<Subject>
    {
        Require(site == "nextmoe" && id == "12", "wrong remote source");
        ++calls;
        Subject item(site, id);
        item.fields["original"] = "原名";
        item.fields["description"] = "简介";
        item.fields["cover"] = "https://image.kungal.iloveren.link/example.jpg";
        return item;
    };
    std::vector<std::string> covers;
    requests.cover = [&](const auto& url) -> Result<std::string>
    {
        covers.push_back(url);
        return Error(8, "SOURCE_TIMEOUT", "离线");
    };
    const auto pending = PendingMetadata(viewer);
    Require(imported.editions.size() == 2 && pending.size() == 1 &&
                std::get<Error>(FillSyncedMetadata(viewer, pending.front(), requests, {})).code ==
                    "SOURCE_TIMEOUT",
            "metadata per work or offline cover");
    const auto saved = Value(viewer.GetMetadata(game.id));
    Require(saved.fields.at("original").value == "原名" && saved.fields.at("description").value == "手填" &&
                Value(viewer.Show(game.id)).title == game.title,
            "synced subject or manual overrides");
    Value(download.Run(run));
    const auto retry = PendingMetadata(viewer);
    Require(retry.size() == 1 &&
                std::holds_alternative<Error>(FillSyncedMetadata(viewer, retry.front(), requests, {})) &&
                calls == 1,
            "cover retry repeated subject lookup");
    // 资料齐备的二次同步可以直接执行。复核前封面消失时，原计划不能授权新增联网任务。
    auto inspect = run;
    inspect.preview = true;
    inspect.confirmed = false;
    const auto cover = viewer.File().parent_path() / "covers" / (game.id + ".png");
    fs::create_directories(cover.parent_path());
    std::ofstream(cover) << "fixture";
    const auto ready = Value(download.Run(inspect));
    Require(ready.at("metadata_ready") == true, "complete metadata requested a lookup");
    fs::remove(cover);
    auto apply = run;
    apply.expectedState = ready.at("sync_state");
    const auto changed = download.Run(apply);
    Require(std::holds_alternative<Error>(changed) && std::get<Error>(changed).code == "PLAN_CHANGED" &&
                PendingMetadata(viewer).empty() && Value(download.Run(inspect)).at("metadata_ready") == false,
            "missing cover bypassed metadata consent");
    Value(sender.ApplySubject(game.id, Subject("bangumi", "42"), Value(sender.Show(game.id)).revision, true));
    Value(upload.Run(run));
    Value(download.Run(run));
    const auto linked = Value(viewer.GetMetadata(game.id));
    Require(linked.external_ids.at("bangumi") == "42", "later source missing on linked game");
    // 移出后仍保留月幕原值。即使档案优先显示它，也只能从本次恢复的来源补图。
    Subject previous("ymgal", "35584"), second("bangumi", "42");
    previous.fields["cover"] = "https://cdn.ymgal.games/archive/main/previous.jpg";
    second.fields["original"] = "原名";
    second.fields["cover"] = "https://lain.bgm.tv/pic/cover/example.jpg";
    Value(viewer.ApplySubjects(game.id, {previous, second}, linked.revision, true));
    auto order = DefaultSourceOrder();
    auto& sites = order.at("cover");
    std::iter_swap(sites.begin(), std::ranges::find(sites, "ymgal"));
    Value(SaveSourceOrder(viewer.File(), order));
    Value(viewer.Remove(game.id, std::nullopt, false, true));
    run.checkOnly = true;
    Value(download.Run(run));
    run.checkOnly = false;
    run.preview = true;
    run.confirmed = false;
    const auto plan = Value(download.Run(run));
    Require(plan.at("items").size() == 2 && plan.at("items").front().at("identity_match") == "restore" &&
                Value(viewer.List()).empty(),
            "check or preview restored a removed game");
    run.expectedState = plan.at("sync_state");
    run.preview = false;
    run.confirmed = true;
    Value(download.Run(run));
    run.expectedState.clear();
    Value(download.Run(run));
    const auto restored = Value(viewer.GetMetadata(game.id));
    const auto history = Value(Playtime(viewer.File()).List(game.id));
    Require(history.size() == 1 && history.front().seconds == 7, "restored playtime");
    Require(Value(viewer.Show(game.id)).editions.size() == 2 && restored.external_ids.at("bangumi") == "42" &&
                restored.fields.at("description").value == "手填",
            "restoring a synced game lost local data");
    covers.clear();
    const auto jobs = PendingMetadata(viewer);
    Require(restored.fields.at("cover").source == "ymgal" && jobs.size() == 1 &&
                std::holds_alternative<Error>(FillSyncedMetadata(viewer, jobs.front(), requests, {})) &&
                covers == std::vector<std::string>{second.fields.at("cover"), saved.fields.at("cover").value},
            "restored cover did not retry the synced sources in profile order");
    Removal removal;
    removal.propagate = true;
    removal.confirmed = true;
    Value(clock.Remove(history.front().id, history.front().revision, removal));
    auto check = run;
    check.selection.clear();
    check.edition = history.front().edition_id;
    check.preview = true;
    check.confirmed = false;
    Require(Value(upload.Run(check)).at("range").at("sessions").at("deleted_upload") == 1,
            "preview missed an outgoing session deletion");
    Value(upload.Run(run));
    Require(Value(download.Run(check)).at("range").at("sessions").at("deleted_download") == 1 &&
                Value(upload.Run(check)).at("range").at("sessions").at("deleted_upload") == 0,
            "session deletion counted outside this transfer");
    Value(sender.Remove(game.id, std::nullopt, false, true));
    Value(upload.Run(run));
    Require(Value(sender.List()).empty() && Value(upload.Summaries({game.id})).empty(),
            "removed game reappeared in the library or sync summary");

    // 复用双版本的查看端。第二个目标未检查待下载，跨目标汇总仍应分别保留时间冲突和存档故障。
    const auto other = Value(viewer.Add("其他作品"));
    const auto target = root / "second-target";
    fs::create_directory(target);
    options.scope = "both";
    Value(download.Add("second", Utf8(target), 3, true, options));
    {
        Database db(viewer.File(), Access::Write);
        db.Execute(R"sql(
            INSERT INTO transfers(remote_id,edition_id,module,error)
            SELECT r.id,e.id,'sessions','IDENTITY_CONFLICT' FROM remotes r,editions e
            WHERE r.name='second' AND e.name='新版';
            INSERT INTO transfers(remote_id,edition_id,module,error)
            SELECT r.id,e.id,'saves','TRANSFER_FAILED' FROM remotes r,editions e
            WHERE r.name='second' AND e.name='初版';
        )sql");
    }
    const auto summary = Value(download.Summaries({game.id}));
    const auto rows = Value(download.Status("", game.id));
    Require(Value(download.Status()).size() == 6 && rows.size() == 4 &&
                rows.front().at("sessions").at("download").is_null() &&
                rows.back().at("saves").at("state") == "disabled" && summary.size() == 1 &&
                summary.at(game.id).sessions == "identity_conflict" &&
                summary.at(game.id).saves == "failed" && Value(download.Summaries({})).empty(),
            "scoped sync status or priority");
    PrivacyRequest hide;
    hide.action = "hide";
    hide.game = other.id;
    hide.revision = other.revision;
    hide.confirmed = true;
    Value(Privacy(viewer.File(), hide, "test-only"));
    Require(Value(download.Summaries({other.id})).empty() && Value(download.Status("", other.id)).empty(),
            "hidden game leaked through scoped sync status");
}

void CheckMetadata(const fs::path& root)
{
    const auto file = root / "sources" / "atri.db";
    Library library(file);
    Subjects sites;
    auto& first = sites.emplace_back("bangumi", "42");
    first.fields["original"] = "原作";
    first.fields["description"] = "简介";
    first.fields["developer"] = "制作组";
    first.fields["rating"] = "8.4";
    first.fields["tags"] = "A\nB";
    auto& second = sites.emplace_back("vndb", "v42");
    second.fields["original"] = "Original";
    second.fields["developer"] = "Studio";
    second.fields["tags"] = "B\nC";
    second.fields["rating"] = "82";
    sites.front().references["vndb"] = "v42";
    sites.back().fields["aliases"] = "原作";
    auto sequel = sites.back();
    sequel.external_id = "v43";
    sequel.fields["edition"] = "FD";
    sites.front().fields["edition"] = "原版";
    const auto match = CompareSubjects(sites.front(), sites.back());
    const auto conflict = CompareSubjects(sites.front(), sequel);
    Require(match.title == Evidence::Same && match.reference == Evidence::Same &&
                conflict.reference == Evidence::Different && conflict.differentEdition &&
                conflict.Rank() < match.Rank(),
            "cross-site evidence");
    const auto game = Value(library.Add("自定标题", "原版", root / "other.exe", "", sites));
    auto current = Value(library.EditField(game.id, "description", "锁定", 1));
    Require(current.external_ids.size() == 2 && current.fields.at("original").value == "Original" &&
                current.fields.at("tags").value == "A\nB\nC" &&
                current.alternatives.at("rating").size() == 2 && !current.fields.contains("rating"),
            "source merge");
    auto order = DefaultSourceOrder();
    const auto prefer = [&](const char* key, const char* site)
    {
        auto& list = order.at(key);
        std::iter_swap(list.begin(), std::find(list.begin(), list.end(), site));
    };
    prefer("original", "bangumi");
    prefer("developer", "bangumi");
    const auto preview = MergeMetadata(current, order);
    Require(preview.fields.at("original").value == "原作" && preview.fields.at("description").locked &&
                ReadSourceOrder(file) == DefaultSourceOrder(),
            "preview changed settings");
    Value(SaveSourceOrder(file, order));
    Library reopened(file);
    Require(ReadSourceOrder(file) == order && Value(reopened.Developers()).contains("制作组") &&
                Value(reopened.List("", "", "original")).front().display_title == "原作" &&
                Value(reopened.Show(game.id)).title == "自定标题",
            "profile priority");
    Value(SaveSourceOrder(file, DefaultSourceOrder()));
    Require(Value(library.GetMetadata(game.id)).fields.at("original").source == "vndb", "reset priority");
    auto suggestion = sites.front();
    suggestion.fields["english"] = "English";
    const std::set<std::string> fields(FillFields().begin(), FillFields().end());
    const auto patch = SelectFill(current, Subjects(1, suggestion), fields, true);
    Require(patch.size() == 1 && patch.front().fields.size() == 1 &&
                patch.front().fields.contains("english") &&
                !SelectFill(current, Subjects(1, suggestion), fields, false)
                     .front()
                     .fields.contains("description"),
            "fill overwrote protected fields");
    Value(library.ApplySubjects(game.id, patch, current.revision, true));
    Require(std::get<Error>(library.ApplySubjects(game.id, patch, current.revision, true)).code ==
                "REVISION_CONFLICT",
            "stale fill");
    sites.front() = Subject("steam", "123");
    const auto other = Value(library.Add("另一个"));
    Require(std::get<Error>(library.ApplySubjects(other.id, sites, 1, true)).code == "BINDING_CONFLICT" &&
                Value(library.GetMetadata(other.id)).external_ids.empty() &&
                std::get<Error>(library.Add("回滚", "原版", "", "", sites)).code == "BINDING_CONFLICT" &&
                Value(library.List("回滚")).empty(),
            "partial bindings after conflict");
    Require(
        std::get<Error>(library.Install(other.id, "新版本", root / u8"星空 游戏.exe", 1, "", sites)).code ==
                "BINDING_CONFLICT" &&
            Value(library.Show(other.id)).editions.size() == 1,
        "partial scan install");
    sites.back().external_id = "v43";
    Require(Value(library.ApplySubjects(other.id, sites, 1, true)).revision == 2 &&
                Value(library.ApplySubjects(other.id, sites, 2, true)).revision == 2,
            "duplicate bindings");
    Subject release("vndb-release", "r42");
    release.fields["edition"] = "Windows";
    release.fields["english"] = "Deluxe";
    release.references["vndb"] = "v43";
    release.references["steam"] = "123";
    auto linked = Value(library.ApplySubject(other.id, release, 2, true));
    Subject local;
    local.references = linked.external_ids;
    Require(linked.external_ids.size() == 3 && linked.fields.at("edition").value == "Windows" &&
                CompareSubjects(local, release).reference == Evidence::Same &&
                Value(library.Show(other.id)).editions.size() == 1,
            "work and release IDs");
    release.references["steam"] = "124";
    Require(CompareSubjects(local, release).reference == Evidence::Different, "conflicting store ID");
    sites.front().fields["edition"] = "Steam";
    sites.back().fields["english"] = "Story";
    const auto defaults = MergeMetadata(linked, DefaultSourceOrder(), sites);
    prefer("english", "vndb-release");
    prefer("edition", "steam");
    const auto chosen = MergeMetadata(defaults, order);
    Require(defaults.fields.at("english").value == "Story" &&
                defaults.fields.at("edition").value == "Windows" &&
                chosen.fields.at("english").value == "Deluxe" && chosen.fields.at("edition").value == "Steam",
            "release field selection");
}

void CheckSaves(const fs::path& root)
{
    const auto file = root / "profile" / "atri.db";
    const auto game = Value(Library(file).Add("存档", "原版", root / "other.exe"));
    const auto installation = game.editions.front().installations.front().id;
    const auto slot = root / "slot.bin";
    Saves saves(file);
    const auto baseline = Value(saves.Observe(installation)).at("observation");
    std::ofstream(slot) << "original";
    fs::create_directories(root / "saves" / "01");
    std::ofstream(root / "saves" / "01" / "state") << "first";
    const auto changes = Value(saves.Observe(installation, baseline));
    const auto& folders = changes.at("directories");
    Require(changes.at("candidates").size() == 2 && folders.size() == 1 &&
                folders.front().at("root").at("base") == "game" &&
                folders.front().at("root").at("path") == "saves" &&
                folders.front().at("confidence") == "medium",
            "sampling did not separate the save directory from the game directory");
    const auto folder = root / "savedata";
    fs::create_directories(folder / "slot");
    std::ofstream(folder / "Save.log") << "log";
    std::ofstream(folder / "save01.png") << "preview";
    std::ofstream(folder / "save.cfg") << "settings";
    std::ofstream(folder / "slot" / "AutoSAVE.bin") << "auto";
    const auto single = Value(saves.Observe(installation, changes.at("observation")));
    Require(single.at("directories").front().at("confidence") == "medium" &&
                single.at("directories").front().at("matched_save_files") == 1,
            "unrelated changes inflated save confidence");
    std::ofstream(folder / "quickSave02.dat") << "quick";
    std::ofstream(folder / "03.sav") << "manual";
    const auto batch = Value(saves.Observe(installation, baseline));
    const auto& top = batch.at("directories").front();
    const auto& filesByConfidence = batch.at("candidates");
    Require(top.at("root").at("path") == "savedata" && top.at("confidence") == "high" &&
                top.at("matched_save_files") == 3 && top.at("changed_files") == 6 &&
                filesByConfidence.front().at("confidence") == "high" &&
                std::ranges::count_if(filesByConfidence,
                                      [](const Json& item)
                                      {
                                          return item.at("confidence") == "high";
                                      }) == 3,
            "save names in one folder did not rank above unrelated changes");
    for (const auto* name : {"UserData", "Game_Data", "nViDiA App", "D3DSCache"})
    {
        fs::create_directories(root / name);
    }
    std::ofstream(root / "UserData" / "state.bin") << "progress";
    std::ofstream(root / "Game_Data" / "resources.assets") << "asset";
    std::ofstream(root / "nViDiA App" / "slot.sav") << "driver";
    std::ofstream(root / "D3DSCache" / "index.dat") << "cache";
    const auto data = Value(saves.Observe(installation, batch.at("observation")));
    const auto& ranked = data.at("directories");
    Require(ranked.size() == 2 && data.at("candidates").size() == 2 &&
                ranked.front().at("root").at("path") == "UserData" &&
                ranked.front().at("confidence") == "medium" && ranked.back().at("confidence") == "low",
            "data folder evidence or graphics cache filtering failed");
    const auto rule = Saves::Json::parse(
        R"({"schema_version":1,"roots":[{"id":"slot","kind":"file","base":"game","path":"slot.bin"}]})");
    auto localRule = rule;
    localRule["roots"][0]["base"] = "absolute";
    localRule["roots"][0]["path"] = Utf8(slot);
    Value(saves.Configure(installation, localRule, game.revision, false, true));
    Require(Value(saves.ExportRules(installation)).at("roots") == rule.at("roots") &&
                Value(saves.Rules(installation)).at("rules").at("roots") == localRule.at("roots"),
            "portable rule export leaked a local path or changed the original");
    const auto files = Value(saves.PreviewBackup(installation));
    Require(files.at("roots").at("slot").at("included").at("file") == 8 &&
                Value(saves.List(installation)).empty(),
            "backup preview missed the selected file or published a snapshot");
    const auto id = Value(saves.Backup(installation)).at("id").get<std::string>();
    std::ofstream(slot) << "changed";
    Require(Value(saves.Compare(installation, "", id)).size() == 1, "missing save diff");
#ifdef _WIN32
    RestoreSnapshot(saves, installation, id);
    std::string bytes;
    std::ifstream(slot) >> bytes;
    Require(bytes == "original" && Value(saves.List(installation)).size() == 2, "restore or rollback point");
#endif
    const auto other = root / "second.exe";
    std::ofstream(other) << "another edition";
    const auto updated = Value(Library(file).Install(game.id, "新版", other, 2));
    const auto& version = *std::ranges::find(updated.editions, "新版", &Edition::name);
    const auto& receiver = version.installations.front().id;
    Value(saves.Configure(receiver, rule, updated.revision, false, true));
    Require(Value(saves.List(receiver)).empty(), "shared before approval");
    auto shared = rule;
    shared["compatible_editions"] = Saves::Json::array();
    shared["compatible_editions"].push_back(game.editions.front().id);
    Value(saves.Configure(receiver, shared, updated.revision + 1, false, true));
    Require(Value(saves.List(receiver)).front().at("shared") &&
                !Value(saves.ExportRules(receiver)).contains("compatible_editions"),
            "local edition permission missing or exported");
    const Journal journal(file);
    const auto picture = Value(journal.Capture(game.id, "\x89PNG\r\n\x1a\nfixture", false));
    const auto shot = picture.at("id").get<std::string>();
    const auto original = HashFile(journal.Picture(shot));
    const auto linked = Value(journal.Link(game.id, picture.at("revision"), shot, id));
    const auto item = Value(journal.Gallery(game.id)).at("items").front();
    const auto choices = Value(journal.Snapshots(game.id));
    Require(item.at("snapshot") == id && item.at("snapshot_available") && !choices.empty() &&
                Value(saves.List(installation)).back().at("screenshots").at(0) == shot,
            "missing screenshot or snapshot link");
    const auto hidden = Value(journal.Mark(game.id, linked.at("revision"), shot, true, false));
    Require(!Value(journal.Gallery(game.id)).at("items").front().contains("snapshot") &&
                Value(saves.List(installation)).back().at("screenshots").empty(),
            "snapshot revealed a spoiler");
    Value(journal.Link(game.id, hidden.at("revision"), shot, ""));
    Require(HashFile(journal.Picture(shot)) == original &&
                Value(journal.Gallery(game.id, true)).at("items").front().at("snapshot") == "" &&
                Value(journal.Snapshots(game.id)) == choices,
            "unlink changed image or save");
}

void CheckDatabaseRecovery(const fs::path& root)
{
    const auto file = root / "recovery" / "atri.db";
    const auto original = Value(Library(file).Add("备份时的标题"));
    DatabaseBackups backups(file);
    const auto backup = Value(backups.Create());
    const auto id = backup.at("id").get<std::string>();
    Value(Library(file).Add("后来登记的作品"));
    Require(Value(backups.List()).size() == 3, "manual and scheduled backups");
    const auto target = root / "restored";
    std::ofstream(file, std::ios::binary) << "broken";
    const auto report = automation::Diagnose(Library(file), "", false, "");
    Require(report.at("database") == "damaged" && report.at("schema_version") == 1,
            "failed to diagnose damaged library");
    Value(backups.Restore(id, target, true, false));
    Require(!fs::exists(target), "restore preview wrote data");
    Require(Value(backups.Restore(id, target, false, true)).at("schema_version") == 1,
            "unexpected restored database format");
    const auto games = Value(Library(target / "atri.db").List());
    Require(games.size() == 1 && games.front().id == original.id && fs::file_size(file) == 6,
            "restore must preserve both identities and damaged source");
    Require(std::get<Error>(backups.Restore(id, target, false, true)).exit_code == 7, "replace profile");
    std::ofstream(file.parent_path() / "atri.db.backups" / (id + ".db"), std::ios::app) << "bad";
    Require(std::get<Error>(backups.Restore(id, root / "bad", false, true)).code == "DAMAGED_BACKUP" &&
                !fs::exists(root / "bad"),
            "damaged backup published");

    // 分别验证版本不符和版本相同但缺少字段，两种情况都不能改动原库。
    const auto reject = [](const fs::path& mismatch, const char* sql)
    {
        Database(mismatch, Access::Create).Execute(sql);
        const auto before = HashFile(mismatch);
        Require(automation::Diagnose(Library(mismatch), "", false, "").at("database") == "unsupported",
                "failed to diagnose incompatible library");
        Require(std::get<Error>(Library(mismatch).List()).code == "UNSUPPORTED_SCHEMA" &&
                    std::get<Error>(Library(mismatch).Add("禁止写入")).code == "UNSUPPORTED_SCHEMA" &&
                    std::get<Error>(DatabaseBackups(mismatch).Create()).code == "UNSUPPORTED_SCHEMA" &&
                    HashFile(mismatch) == before,
                "incompatible schema accepted or modified");
    };
    reject(root / "wrong-version" / "atri.db", "PRAGMA user_version=0");
    reject(target / "atri.db", "ALTER TABLE privacy DROP COLUMN generation");
}

void CheckSleep(const fs::path& root)
{
    using namespace std::chrono;
    Library library(root / "sleep.db");
    const auto game = Value(library.Add("跨年"));
    GameChanges completed;
    completed.status = "completed";
    completed.expected_revision = game.revision;
    const auto finished = Value(library.Update(game.id, completed));
    Playtime clock(library.File());
    ProcessGroups active;
    active[game.editions.front().id].insert("1:12");
    const auto midnight = sys_days(year(2026) / January / 1) - hours(8);
    const ActiveInstallations none;
    Value(clock.Sample(active, 1000, false, none, midnight - seconds(10)));
    Require(Value(library.Show(game.id, finished.revision)).status == "completed",
            "replay should preserve completion");
    Value(clock.Sample(active, 9000, false, none, midnight - seconds(2)));
    // 清醒时钟在整个元旦停走。恢复时还未到常规的 30 秒写入点。
    Value(clock.Sample(active, 9000, false, none, midnight + days(1) + seconds(18)));
    Value(clock.Sample(ProcessGroups(), 13000, true, none, midnight + days(1) + seconds(22)));
    const auto totals = [&](int y)
    {
        YearFilter filter;
        filter.year = y;
        filter.offsetMinutes = 480;
        return Value(Statistics(library, filter));
    };
    const auto first = totals(2026);
    Require(totals(2025).at("seconds") == 8 && first.at("days").size() == 1 &&
                first.at("days").at("2026-01-02") == 4,
            "sleep counted as playtime");
    Value(clock.Edit(Value(clock.List()).front().id, 1, 19));
    Require(totals(2025).at("seconds") == 12 && totals(2026).at("days").at("2026-01-02") == 7,
            "edited session lost time across year boundary");
    YearFilter query;
    query.year = 2026;
    query.offsetMinutes = 480;
    const sys_days through(year(2026) / January / 2);
    auto view = Value(Overview(library, query, through, 7));
    Require(view.total == 19 && view.daily.size() == 2 && view.daily.at(through) == 7 &&
                view.ranking.at(0).seconds == 19 && view.recent.at(0).seconds == 19,
            "rolling overview lost the previous year or counted sleep");
    Require(Value(Overview(library, query, through, 1)).ranking.front().seconds == 7, "rolling range");
    query.exclude.push_back(game.id);
    view = Value(Overview(library, query, through, 7));
    Require(!view.total && view.statuses.empty() && view.recent.empty() && view.daily.empty(),
            "excluded game in overview");
}

void CheckSessions(const fs::path& root)
{
    const auto file = root / "playtime.db";
    const auto game = Value(Library(file).Add("时长", "原版", root / "other.exe"));
    const auto& version = game.editions.front();
    Playtime monitor(file);
    const auto targets = Value(monitor.SetPrograms(game.id, version.installations.front().id,
                                                   std::vector<fs::path>(1, root / u8"星空 游戏.exe"), 1));
    Require(targets.size() == 1 && targets.front().edition_id == version.id, "tracking override");
    ProcessGroups active;
    auto& processes = active[version.id];
    processes.insert("27:100");
    ActiveInstallations current;
    current[version.id] = version.installations.front().id;
    const auto before = Value(Library(file).Show(game.id));
    Value(monitor.Sample(active, 1000, false, current));
    const auto started = Value(Library(file).Show(game.id));
    Require(before.status == "unplayed" && started.status == "playing" &&
                started.revision == before.revision + 1,
            "start should mark game playing");
    Require(!Value(monitor.Sample(active, 30999)) && Value(monitor.Sample(active, 31000)), "checkpoint");
    auto session = Value(monitor.List(game.id)).front();
    Require(session.installation_id == current.at(version.id) && session.seconds == 30 &&
                std::get<Error>(monitor.Edit(session.id, 1, 0)).exit_code == 10,
            "live edit");
    processes.insert("28:200");
    Value(monitor.Sample(active, 32000));
    processes.erase("27:100");
    Value(monitor.Sample(active, 36000));
    Playtime resumed(file);
    Value(resumed.Sample(active, 41000));
    processes.clear();
    processes.insert("28:300");
    Playtime restarted(file);
    Value(restarted.Sample(active, 65000));
    Value(restarted.Sample(ProcessGroups(), 69000));
    Require(Value(Library(file).Show(game.id)).revision == started.revision,
            "repeated sessions should not keep changing the game revision");
    const auto history = Value(restarted.List(game.id));
    Require(history.size() == 2 && history[0].seconds + history[1].seconds == 44, "overlap or reused PID");
    const auto edited = Value(restarted.Edit(session.id, 1, 60));
    Require(edited.state == "interrupted" && edited.revision == 2 &&
                std::get<Error>(restarted.Edit(session.id, 1, 0)).exit_code == 7,
            "recovery or stale edit");

    const Library library(file);
    const auto other = Value(library.Add(game.title));
    Value(library.EditField(other.id, "released", "2020年2月1日", other.revision));
    Value(library.EditField(other.id, "english", "Second", 2));
    const auto sortedTitles = Value(library.List("", "", "english", "title", LibraryView("-released")));
    Require(sortedTitles.front().display_title == "Second" && sortedTitles.front().subtitle == game.title &&
                sortedTitles.back().display_title == game.title && sortedTitles.back().subtitle.empty(),
            "display field order or fallback");
    const auto ordered = [&](const std::string& field)
    {
        return Value(library.List("", "", "", "", LibraryView(field)));
    };
    Require(ordered("play_seconds").front().play_seconds == 64 &&
                ordered("-last_played").front().id == game.id && ordered("released").front().id == other.id &&
                ordered("-released").front().id == other.id &&
                ordered("-title").front().id == std::min(game.id, other.id),
            "library order or missing keys");
    Journal personal(file);
    Review review;
    review.rating = 9;
    review.tags.emplace_back("珍藏");
    review.tags.emplace_back(" 珍藏 ");
    review.note = "个人笔记";
    review.comment = "仅短评";
    auto saved = Value(personal.SetPersonal(game.id, Value(library.Show(game.id)).revision, review));
    Subject site("bangumi", "123");
    site.fields["tags"] = "来源标签";
    site.fields["developer"] = "应隐藏的开发商";
    site.fields["rating"] = "8.3";
    const auto metadata = Value(library.ApplySubject(game.id, site, saved.at("revision"), true));
    const auto reread = Value(Journal(file).Personal(game.id));
    Require(reread.at("rating") == 9 && reread.at("note") == review.note && reread.at("tags").size() == 1 &&
                reread.at("comment") == review.comment &&
                Value(personal.Personal(other.id)).at("rating") == 0 &&
                std::get<Error>(personal.SetPersonal(game.id, saved.at("revision"), Review())).code ==
                    "REVISION_CONFLICT",
            "personal review isolation");
    LibraryView combined;
    combined.developer = "应隐藏的开发商";
    auto& criteria = combined.filter;
    criteria.installed = "yes";
    criteria.source = "bangumi";
    criteria.rating_min = 9;
    criteria.seconds_max = 64;
    criteria.personal.tags.emplace_back("珍藏");
    criteria.site.tags.emplace_back("来源标签");
    const auto matches = [&]
    {
        return Value(library.List(game.title, "", "", "", combined));
    };
    Require(matches().at(0).id == game.id, "combined filters");
    criteria.site.mode = "exclude";
    Require(matches().empty(), "excluded site tag");
    criteria = LibraryFilter();
    combined.developer.clear();
    criteria.released_to = "2020";
    Require(matches().size() == 1 && matches().front().id == other.id, "missing release day");
    criteria.released_to.clear();
    criteria.rating_max = 10;
    Require(matches().size() == 1, "unrated included");
    Value(personal.SetPersonal(game.id, metadata.revision, Review()));
    Require(matches().empty(), "rating change");
    Require(Value(personal.Personal(game.id)).at("tags").empty() &&
                Value(library.GetMetadata(game.id)).fields.at("tags").value == "来源标签",
            "source tags modified");
    Collections folders(file);
    const auto custom = Value(folders.Save("", "准备玩"));
    Value(folders.SetMember(custom, game.id, true));
    Value(folders.SetMember(custom, other.id, true));
    Value(folders.SetMember(custom, game.id, true));
    Value(folders.SetMember("favorites", game.id, true));
    Value(folders.Move(custom, other.id, game.id));
    const auto members = Value(Collections(file).List()).back().Select(Value(library.List()));
    Require(members.size() == 2 && members.front().id == other.id, "collection order or duplicate");
    std::vector<EditTarget> selected;
    selected.emplace_back(game.id, Value(library.Show(game.id)).revision);
    selected.emplace_back(other.id, Value(library.Show(other.id)).revision);
    selected.push_back(selected.front());
    BatchChange tag(BatchChange::Field::Tag, "批量");
    Require(Value(EditSelection(library, selected, tag, true)).size() == 2 &&
                Value(personal.Personal(game.id)).at("tags").empty(),
            "preview wrote tags");
    Value(library.EditField(other.id, "english", "Changed", selected[1].revision));
    const auto applied = Value(EditSelection(library, selected, tag, false));
    Require(!applied.front().error && applied.back().error &&
                applied.back().error->code == "REVISION_CONFLICT" &&
                Value(personal.Personal(game.id)).at("tags").front() == "批量" &&
                Value(personal.Personal(other.id)).at("tags").empty(),
            "batch conflict isolation");
    selected[1] = applied.back().target;
    Value(
        EditSelection(library, selected, BatchChange(BatchChange::Field::Collection, custom, false), false));
    Require(Value(folders.List()).back().games.size() == 1, "batch membership revision");
    Value(folders.Remove(custom));
    Require(Value(folders.List()).front().Contains(game.id) && Value(library.List()).size() == 2,
            "collection removal");
    Value(library.Remove(other.id, std::nullopt, false, true));
    Removal removal;
    removal.propagate = true;
    Require(std::get<Error>(restarted.Remove(session.id, 2, removal)).exit_code == 6, "unconfirmed deletion");
    removal.preview = true;
    Require(Value(restarted.Remove(session.id, 2, removal)).seconds == 60 &&
                Value(restarted.List(game.id)).size() == 2,
            "session deletion preview");
    removal.preview = false;
    removal.confirmed = true;
    Require(Value(restarted.Remove(session.id, 2, removal)).revision == 3 &&
                Value(restarted.List(game.id)).size() == 1,
            "session deletion");
    Journal journal(file);
    Route route;
    route.name = "隐藏分支";
    route.spoiler = true;
    Value(journal.Edit(game.id, Value(library.Show(game.id)).revision, route, false, false));
    Require(!Value(journal.Routes(game.id)).at("items").front().contains("name"), "spoiler");
    PrivacyRequest request;
    request.action = "hide";
    request.game = game.id;
    request.revision = Value(library.Show(game.id)).revision;
    request.confirmed = true;
    Value(Privacy(file, request, "test-only"));
    YearFilter filter;
    filter.year = int(
        std::chrono::year_month_day(std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()))
            .year());
    Require(Value(library.Developers()).empty(), "hidden developer");
    MetadataRequests offline;
    offline.search = [](const auto&, const auto&) -> Result<Subjects>
    {
        throw std::runtime_error("unexpected batch disclosure");
    };
    BatchQuery query;
    query.site = "ymgal";
    query.title = game.title;
    Require(std::holds_alternative<Error>(BatchLookup(library, query, offline)), "batch source restriction");
    query.site = "bangumi";
    query.title = Utf8(root / "other.exe");
    Require(std::holds_alternative<Error>(BatchLookup(library, query, offline)), "path in search");
    query.title = game.title;
    query.game = game.id;
    query.revision = request.revision;
    Require(std::holds_alternative<Error>(BatchLookup(library, query, offline)), "hidden work in batch");
    Require(Value(EditSelection(library, selected, tag, true)).empty() &&
                Value(EditSelection(library, selected, tag, false)).empty(),
            "hidden batch items");
    Require(Value(library.List()).empty() && Value(monitor.List()).empty() &&
                Value(folders.List()).front().games.empty() &&
                Value(Statistics(library, filter)).at("seconds") == 0 &&
                std::holds_alternative<Error>(personal.Personal(game.id)) &&
                std::holds_alternative<Error>(journal.Routes(game.id, true)),
            "private records exposed");
}
} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
{
    const auto fixture = Fixture(argc, argv);
    if (fixture >= 0)
    {
        return fixture;
    }
    std::wstring executable(32768, L'\0');
    const auto executableSize =
        GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!executableSize || executableSize >= executable.size())
    {
        return 2;
    }
    testExecutable = fs::canonical(executable.substr(0, executableSize));
#else
int main()
{
#endif
    const auto name =
        "atribox-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    // macOS 的临时目录通常经 /var 链接到 /private/var，测试与生产一样拒绝目录跳转。
    const auto root = fs::canonical(fs::temp_directory_path()) / name;
    if (!fs::create_directory(root))
    {
        return 1;
    }
    try
    {
        CheckDiscovery(root);
        CheckLibrary(root);
        CheckSteam(root);
#ifdef _WIN32
        CheckPresets(root);
        CheckSaveMonitor(root);
#endif
        CheckMetadata(root);
        CheckSyncedMetadata(root);
        CheckSessions(root);
        CheckSleep(root);
        CheckSaves(root);
        CheckDatabaseRecovery(root);
        fs::remove_all(root);
        return 0;
    }
    catch (const std::exception& ex)
    {
        std::cerr << ex.what() << '\n';
        fs::remove_all(root);
        return 1;
    }
}
