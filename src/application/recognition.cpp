#include "application/recognition.hpp"
#include "application/steam_manifest.hpp"
#include "application/store.hpp"
#include "core/path.hpp"

#include <algorithm>
#include <regex>
#include <sstream>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace atri
{
namespace
{
std::string TitleKey(std::string text)
{
    std::erase_if(text,
                  [](char c)
                  {
                      return c == ' ' || c == '\t' || c == '\r' || c == '_' || c == '-';
                  });
    for (auto& c : text)
    {
        if (c >= 'A' && c <= 'Z')
        {
            c += 'a' - 'A';
        }
    }
    return text;
}

bool Decoration(const std::string& text)
{
    // 只去掉已知的发行标记。括号中的副标题、续作编号和 FD 都可能用于区分作品。
    static const std::regex marker(
        R"((\d{6}|\d{8}|(?:19|20)\d\d[.-]\d\d[.-]\d\d|v(?:er\.?)?\d+(\.\d+)*|chs|cht|x64|x86|steam|汉化(?:版)?|简体中文|繁体中文|中文版|体験版|体验版|初回版|免安装))",
        std::regex::icase);
    return text.ends_with("汉化组") || (text.starts_with("简体") && text.ends_with("汉化")) ||
           text.ends_with("汉化补丁") || (text.size() < 64 && std::regex_match(text, marker));
}

std::string Clean(std::string text, bool executable)
{
    constexpr std::string_view space = " \t\r\n_";
    while (!text.empty())
    {
        text.erase(text.find_last_not_of(space) + 1);
        text.erase(0, text.find_first_not_of(space));
        const auto before = text.size();
        for (const auto& [left, right] : {std::pair<std::string_view, std::string_view>("[", "]"),
                                          {"【", "】"},
                                          {"(", ")"},
                                          {"（", "）"}})
        {
            const auto end = text.find(right);
            if (text.starts_with(left) && end != std::string::npos &&
                Decoration(text.substr(left.size(), end - left.size())))
            {
                text.erase(0, end + right.size());
            }
            const auto start = text.rfind(left);
            if (text.ends_with(right) && start != std::string::npos &&
                Decoration(
                    text.substr(start + left.size(), text.size() - start - left.size() - right.size())))
            {
                text.erase(start);
            }
        }
        const auto split = text.find_last_of(space);
        if (split != std::string::npos && Decoration(text.substr(split + 1)))
        {
            text.erase(split);
        }
        // CHS 可能直接拼在程序名后面。不要截断作品目录或产品名。
        if (executable)
        {
            const auto stem = FoldAscii(text);
            if (stem.ends_with("chs32") || stem.ends_with("chs64"))
            {
                text.resize(text.size() - 5);
            }
            else if (stem.ends_with("chs"))
            {
                text.resize(text.size() - 3);
            }
        }
        if (before == text.size())
        {
            break;
        }
    }
    return text;
}

std::string UsableTitle(std::string text, bool executable = false)
{
    // clang-format off
    static constexpr std::string_view generic[] =
    {
        "", "game", "games", "start", "launch", "launcher", "main", "play", "run", "bin", "win64",
        "win32", "x64", "x86", "data", "app", "gal", "galgame", "downloads", "desktop", "游戏",
        "binaries", "release", "windows", "windows64", "tools", "common", "steamapps", "apps",
        "游戏库", "桌面", "下载", "启动", "启动器", "游戏启动器", "启动游戏", "开始游戏", "运行游戏",
        "汉化启动", "汉化启动器", "汉化版启动", "中文启动器", "漢化啟動", "漢化啟動器",
        "kirikiri", "kirikiri2", "krkr", "krkrz", "siglusengine",
        "reallive", "unity", "unityplayer", "unityplayerforwindows", "ren'py", "renpy", "nw", "nw.js",
        "rpgmaker", "newproject", "application", "ゲーム", "吉里吉里", "吉里吉里2"
    };
    // clang-format on
    auto title = Clean(std::move(text), executable);
    if (std::ranges::find(generic, TitleKey(title)) != std::end(generic) || Decoration(title))
    {
        return {};
    }
    return title;
}

#ifdef _WIN32
void VersionNames(const std::filesystem::path& path, std::string& product, std::string& description)
{
    // 只读取用户点选程序的版本资源，目录扫描不为每个文件加载版本块。
    const auto size = GetFileVersionInfoSizeW(path.c_str(), nullptr);
    if (!size || size > 1024 * 1024)
    {
        return;
    }
    std::vector<char> data(size);
    void* translations = nullptr;
    UINT bytes = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) ||
        !VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", &translations, &bytes) ||
        bytes < 2 * sizeof(WORD))
    {
        return;
    }
    const auto* language = static_cast<const WORD*>(translations);
    for (const auto& [field, target] :
         {std::pair{L"ProductName", &product}, {L"FileDescription", &description}})
    {
        wchar_t key[80];
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\%ls", language[0], language[1], field);
        void* value = nullptr;
        UINT length = 0;
        if (VerQueryValueW(data.data(), key, &value, &length) && length > 1 && length <= 256)
        {
            std::wstring name(static_cast<const wchar_t*>(value), length - 1);
            if (name.find_first_of(L"/\\:\r\n") == std::wstring::npos &&
                name.find(L'\0') == std::wstring::npos)
            {
                *target = UsableTitle(Utf8(name));
            }
        }
    }
}
#endif

bool Matches(const Subject& subject, const std::string& key)
{
    for (const auto* field : {"original", "name_cn", "english", "aliases"})
    {
        const auto found = subject.fields.find(field);
        if (found == subject.fields.end())
        {
            continue;
        }
        std::istringstream lines(found->second);
        for (std::string line; std::getline(lines, line);)
        {
            if (TitleKey(line) == key)
            {
                return true;
            }
        }
    }
    return false;
}

using Keys = std::set<std::u32string>;

void AddKeys(Keys& keys, const Subject& subject, const char* field)
{
    const auto found = subject.fields.find(field);
    if (found == subject.fields.end())
    {
        return;
    }
    std::istringstream lines(found->second);
    for (std::string line; std::getline(lines, line);)
    {
        auto key = storage::TitleKey(line);
        if (!key.empty())
        {
            keys.insert(std::move(key));
        }
    }
}

Evidence Compare(const Keys& first, const Keys& second)
{
    if (first.empty() || second.empty())
    {
        return Evidence::Unknown;
    }
    for (const auto& value : first)
    {
        if (second.contains(value))
        {
            return Evidence::Same;
        }
    }
    return Evidence::Different;
}

Evidence Reference(const Subject& from, const Subject& to)
{
    const auto found = from.references.find(to.source);
    if (found == from.references.end())
    {
        return Evidence::Unknown;
    }
    if (!ValidExternalId(to.source, found->second))
    {
        return Evidence::Ambiguous;
    }
    return found->second == to.external_id ? Evidence::Same : Evidence::Different;
}

} // namespace

MatchEvidence CompareSubjects(const Subject& selected, const Subject& candidate)
{
    MatchEvidence match;
    const auto forward = Reference(selected, candidate);
    const auto reverse = Reference(candidate, selected);
    match.reference = forward == Evidence::Unknown ? reverse : forward;
    if (reverse == Evidence::Different || forward == Evidence::Different)
    {
        match.reference = Evidence::Different;
    }
    // 已有作品可能只绑定了作品号，而候选发行版同时指向作品和商店。任一明确冲突都要提示。
    for (const auto& [site, id] : selected.references)
    {
        const auto other = candidate.references.find(site);
        if (other == candidate.references.end() || match.reference == Evidence::Different)
        {
            continue;
        }
        if (!ValidExternalId(site, id) || !ValidExternalId(site, other->second))
        {
            match.reference = Evidence::Ambiguous;
        }
        else if (id != other->second)
        {
            match.reference = Evidence::Different;
        }
        else if (match.reference == Evidence::Unknown)
        {
            match.reference = Evidence::Same;
        }
    }
    const auto compare = [&](auto... fields)
    {
        Keys first, second;
        (AddKeys(first, selected, fields), ...);
        (AddKeys(second, candidate, fields), ...);
        return Compare(first, second);
    };
    match.title = compare("original", "name_cn", "english", "aliases");
    match.differentOriginal = compare("original") == Evidence::Different;
    match.differentEdition = compare("edition") == Evidence::Different;
    match.developer = compare("developer");
    if (selected.fields.contains("released") && candidate.fields.contains("released"))
    {
        const auto left = storage::ReleaseDay(selected.fields.at("released"));
        const auto right = storage::ReleaseDay(candidate.fields.at("released"));
        if (left && right)
        {
            // 只有年份的资料不能证明两个发行日相同。
            const int unit = left % 10000 == 0 || right % 10000 == 0 ? 10000
                             : left % 100 == 0 || right % 100 == 0   ? 100
                                                                     : 1;
            if (left / unit != right / unit)
            {
                match.release = Evidence::Different;
            }
            else if (left == right && unit == 1)
            {
                match.release = Evidence::Same;
            }
        }
    }
    return match;
}

int MatchEvidence::Rank() const
{
    // 只用于站内排序，不据此自动勾选。明确的跨站编号优先于所有文字证据。
    const auto score = [](Evidence value)
    {
        return value == Evidence::Same ? 1 : value == Evidence::Different ? -1 : 0;
    };
    return 16 * score(reference) + 4 * score(title) + score(developer) + score(release) -
           2 * differentEdition - differentOriginal;
}

bool HasChineseName(std::string_view name)
{
    // 中日文共用汉字，含假名的原名不能只凭其中的汉字判为中文版。
    bool han = false;
    for (const auto ch : storage::TitleKey(name))
    {
        if (ch >= 0x3040 && ch <= 0x30ff)
        {
            return false;
        }
        if ((ch >= 0x3400 && ch <= 0x4dbf) || (ch >= 0x4e00 && ch <= 0x9fff) ||
            (ch >= 0x20000 && ch <= 0x2ee5f) || (ch >= 0x30000 && ch <= 0x3347f))
        {
            han = true;
        }
    }
    return han;
}

RecognizedTitles RecognizeTitles(const std::filesystem::path& program, const std::filesystem::path& selected,
                                 const std::filesystem::path& folder, const std::string& steamTitle,
                                 const std::filesystem::path& scanRoot)
{
    std::string shortcut, product, description;
    if (!selected.empty() && selected != program)
    {
        shortcut = UsableTitle(Utf8(selected.stem()));
    }
#ifdef _WIN32
    if (!selected.empty())
    {
        VersionNames(program, product, description);
    }
#endif
    const auto executable = UsableTitle(Utf8(program.stem()), true);
    auto parent = program.parent_path();
    auto directory = UsableTitle(Utf8(parent.filename()));
    const auto& boundary = scanRoot.empty() ? folder : scanRoot;
    // 手选的程序可能在库外，仅当扫描根目录确实是其上级时才向上取名。
    const auto relative = boundary.empty() ? std::filesystem::path() : parent.lexically_relative(boundary);
    while (directory.empty() && !relative.empty() && *relative.begin() != ".." && parent != boundary &&
           parent.has_relative_path())
    {
        parent = parent.parent_path();
        directory = UsableTitle(Utf8(parent.filename()));
    }

    // 本地标题用于离线登记和同名关联。搜索换词不能改变本地作品身份。
    RecognizedTitles titles;
    const std::string_view localNames[] = {shortcut, product, description, executable, directory};
    for (const auto name : localNames)
    {
        if (!name.empty())
        {
            titles.local = name;
            break;
        }
    }
    const auto key = TitleKey(titles.local);
    const auto directoryKey = TitleKey(directory);
    // 扫描按目录分组。目录名通常比启动器文件名完整，不能把文件名直接当作作品名。
    if ((!scanRoot.empty() && !directory.empty()) ||
        (directoryKey.size() > key.size() && directoryKey.starts_with(key)))
    {
        titles.local = directory;
    }

    const auto root = folder.empty() || parent == folder ? directory : UsableTitle(Utf8(folder.filename()));
    const auto add = [&](const std::string& title)
    {
        if (!title.empty() &&
            std::ranges::find(titles.search, TitleKey(title), TitleKey) == titles.search.end())
        {
            titles.search.push_back(title);
        }
    };
    // 先比较清理后的中文标题，避免把汉化组名误认成标题语言。
    const std::string* preferred[] = {&root, &executable, &product};
    for (const auto* title : preferred)
    {
        if (HasChineseName(*title))
        {
            add(*title);
        }
    }
    if (!steamTitle.empty())
    {
        add(UsableTitle(steamTitle));
    }
    add(root);
    add(product);
    add(description);
    add(executable);
    add(shortcut);
    add(directory);
    return titles;
}

std::vector<std::string> SuggestTitles(const std::filesystem::path& program,
                                       const std::filesystem::path& selected,
                                       const std::filesystem::path& folder)
{
    return RecognizeTitles(program, selected, folder).search;
}

std::vector<std::string> SuggestScanTitles(const std::filesystem::path& program,
                                           const std::string& steamTitle,
                                           const std::filesystem::path& scanRoot)
{
    // Steam 按 AppID 分组，启动程序可能在安装目录下的 bin 或其他子目录中。
    if (!steamTitle.empty())
    {
        return RecognizeTitles(program, program, steam::GameFolder(program), steamTitle).search;
    }
    return RecognizeTitles(program, program, {}, {}, scanRoot).search;
}

std::optional<std::size_t> UniqueTitleMatch(const Subjects& matches, const std::string& title)
{
    const auto key = TitleKey(title);
    std::optional<std::size_t> result;
    const auto characters = std::ranges::count_if(key,
                                                  [](unsigned char byte)
                                                  {
                                                      return (byte & 0xc0) != 0x80;
                                                  });
    if (characters < 2 || key.size() < 3)
    {
        return result;
    }
    for (std::size_t i = 0; i < matches.size(); ++i)
    {
        if (Matches(matches[i], key))
        {
            if (result)
            {
                return std::nullopt;
            }
            result = i;
        }
    }
    return result;
}
} // namespace atri
