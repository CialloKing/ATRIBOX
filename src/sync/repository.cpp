#include "sync/repository.hpp"

#include "core/content.hpp"
#include "core/path.hpp"
#include "core/result.hpp"
#include "platform/http.hpp"
#include "sync/git_errors.hpp"

#include <algorithm>
#include <charconv>
#include <sstream>

namespace atri::sync
{
namespace
{
namespace fs = std::filesystem;
using Command = std::vector<std::string>;

template <typename... Args> Command ArgsOf(Args&&... args)
{
    Command result;
    (result.emplace_back(std::forward<Args>(args)), ...);
    return result;
}

std::string Line(std::string text)
{
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r'))
    {
        text.pop_back();
    }
    return text;
}

bool Oid(const std::string& id)
{
    return (id.size() == 40 || id.size() == 64) &&
           id.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::string Object(std::string output)
{
    auto id = Line(std::move(output));
    Require(Oid(id));
    return id;
}

[[noreturn]] void Changed()
{
    throw Error(7, "REMOTE_CHANGED", "远端已变化，请重新获取并合并", true);
}

bool Managed(const std::string& ref)
{
    return ref == mainRef || ref == savesRef || ref.starts_with(tagPrefix);
}

std::string BareFormat(const std::string& path)
{
    const auto check =
        RunGit(ArgsOf("--git-dir=" + path, "rev-parse", "--is-bare-repository", "--show-object-format"));
    if (check.status || !check.output.starts_with("true\n"))
    {
        throw Error(2, "NOT_BARE_REPOSITORY", "拒绝使用工作树或源码仓库，请指定独立裸仓库");
    }
    return Line(check.output.substr(5));
}

bool Matches(const Index& refs, const Index& planned)
{
    return std::ranges::all_of(planned,
                               [&](const auto& change)
                               {
                                   return Lookup(refs, change.first) == change.second;
                               });
}
} // namespace

void Require(bool condition)
{
    if (!condition)
    {
        throw Error(11, "INVALID_REPOSITORY", "同步目标结构或内容不符合协议，已停止同步");
    }
}

bool Identifier(const std::string& value)
{
    if (value.size() != 36)
    {
        return false;
    }
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        const auto c = value[i];
        const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
        if (separator ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
        {
            return false;
        }
    }
    return true;
}

std::string Lookup(const Index& index, const std::string& key)
{
    const auto found = index.find(key);
    return found == index.end() ? "" : found->second;
}

std::string GitLocation(const std::string& location)
{
    if (location.empty())
    {
        throw Error(2, "INVALID_REMOTE", "请填写 Git 仓库地址或本地裸仓库的绝对路径。");
    }
    if (location.size() > 4096)
    {
        throw Error(2, "INVALID_REMOTE", "Git 仓库地址超过 4096 字节，请缩短地址。");
    }
    if (location.front() == '-')
    {
        throw Error(2, "INVALID_REMOTE", "Git 地址不能以短横线开头，请检查复制的地址。");
    }
    if (std::ranges::any_of(location,
                            [](unsigned char c)
                            {
                                return c < 32 || c == 127;
                            }))
    {
        throw Error(2, "INVALID_REMOTE", "Git 地址中含有换行或控制字符，请重新粘贴单行地址。");
    }
    if (location.starts_with("https://") || location.starts_with("ssh://"))
    {
        const auto start = location.find("//") + 2;
        const auto slash = location.find('/', start);
        const auto host = location.substr(start, slash - start);
        if (host.empty() || host.front() == '-')
        {
            throw Error(2, "INVALID_REMOTE", "Git 服务器主机名缺失或无效。请检查协议后的域名。");
        }
        if (slash == std::string::npos || slash + 1 >= location.size())
        {
            throw Error(2, "INVALID_REMOTE", "缺少仓库路径。请复制仓库的完整克隆地址。");
        }
        if (host.find('@') != std::string::npos)
        {
            if (location.starts_with("https://"))
            {
                throw Error(2, "INVALID_REMOTE",
                            "请从 HTTPS 地址中移除用户名、密码或令牌，使用本机凭据登录。");
            }
            if (!host.starts_with("git@") || host.find('@', 4) != std::string::npos)
            {
                throw Error(2, "INVALID_REMOTE",
                            "SSH 用户仅支持 git，请使用 ssh://git@主机/所有者/仓库.git。");
            }
            if (host.size() == 4 || host[4] == '-')
            {
                throw Error(2, "INVALID_REMOTE", "请在 git@ 后填写有效的 SSH 主机名。");
            }
        }
        if (location.find_first_of("?# \\") != std::string::npos)
        {
            throw Error(2, "INVALID_REMOTE", "克隆地址不能包含查询参数、片段、空格或反斜杠。");
        }
        // 只规范化 GitHub 的标准 HTTPS 端点，其他主机、端口和 SSH 保持用户的设置。
        if (location.starts_with("https://") &&
            (FoldAscii(host) == "github.com" || FoldAscii(host) == "github.com:443"))
        {
            return "https://github.com" + location.substr(slash);
        }
        return location;
    }
    if (location.starts_with("git@"))
    {
        throw Error(2, "INVALID_REMOTE", "请把 SSH 简写改为 ssh://git@主机/所有者/仓库.git。");
    }
    auto path = FromUtf8(location);
    if (!path.is_absolute())
    {
        if (location.find("://") != std::string::npos)
        {
            throw Error(2, "INVALID_REMOTE", "Git 网络地址仅支持 https:// 或 ssh:// 协议。");
        }
        throw Error(2, "NOT_BARE_REPOSITORY",
                    "本地仓库需要绝对路径。GitHub 请填写 https://github.com/所有者/仓库.git。");
    }
    if (!fs::is_directory(path))
    {
        throw Error(2, "NOT_BARE_REPOSITORY", "找不到本地 Git 仓库目录，请检查路径和磁盘挂载。");
    }
    if (!fs::is_regular_file(path / "HEAD") || !fs::is_directory(path / "objects") ||
        !fs::is_directory(path / "refs"))
    {
        throw Error(2, "NOT_BARE_REPOSITORY",
                    "该目录缺少裸仓库结构。请在独立的空目录中使用 git init --bare。");
    }
    return Utf8(fs::canonical(path));
}

Repository::Repository(const fs::path& directory, const std::string& location)
    : directory_(directory), location_(GitLocation(location))
{
    CheckPath(directory_);
    // 一次同步仅按目标站点解析一次，首次探测、登录回退和推送后回读共用同一代理。
    httpsProxy_ = SyncHttpsProxy(location_);
    if (location_.starts_with("https://github.com/"))
    {
        gitHubHelper_ = GitHubHelper();
        if (!gitHubHelper_.empty())
        {
            auth_ = GitAuth::GitHubCli;
        }
    }
}

void Repository::OpenCache(const std::string& format)
{
    Require(format == "sha1" || format == "sha256");
    if (fs::exists(directory_ / "HEAD"))
    {
        if (BareFormat(Utf8(directory_)) == format)
        {
            return;
        }
        // 已写入对象的裸仓库不能原地换格式。保留原缓存，另用独立对象库，不改目标绑定。
        directory_ = Below(directory_, format);
        if (fs::exists(directory_ / "HEAD"))
        {
            Require(BareFormat(Utf8(directory_)) == format);
            return;
        }
    }
    fs::create_directories(directory_);
    Require(fs::is_empty(directory_));
    const auto init =
        RunGit(ArgsOf("init", "--bare", "--template=", "--object-format=" + format, Utf8(directory_)));
    if (init.status)
    {
        throw GitFailure(init, "init");
    }
}

GitReply Repository::Remote(const Command& args, std::string* objectFormat) const
{
    if (auth_ == GitAuth::GitHubCli)
    {
        // 只替换当前进程、当前主机的凭据链，避免其他 helper 收到 gh 的登录信息。
        auto command = ArgsOf("-c", "credential.https://github.com.helper=", "-c",
                              "credential.https://github.com.helper=" + gitHubHelper_);
        command.insert(command.end(), args.begin(), args.end());
        auto reply = RunGit(command, {}, httpsProxy_, objectFormat);
        reply.auth = auth_;
        // 仅在 Git 明确没有拿到凭据时回退。拒绝访问或推送结果不明时不换账号重发。
        if (!MissingGitHubCredentials(reply))
        {
            return reply;
        }
        auth_ = GitAuth::SystemFallback;
    }
    auto reply = RunGit(args, {}, httpsProxy_, objectFormat);
    reply.auth = auth_;
    return reply;
}

GitReply Repository::Call(const Command& args, std::string_view input) const
{
    auto cmd = ArgsOf("--no-replace-objects", "--git-dir=" + Utf8(directory_), "-c",
                      "core.hooksPath=" + Utf8(directory_ / "disabled-hooks"), "-c", "user.name=AtriBox",
                      "-c", "user.email=local@atribox.invalid", "-c", "commit.gpgSign=false", "-c",
                      "push.followTags=false", "-c", "gc.auto=0", "-c", "protocol.ext.allow=never");
    cmd.insert(cmd.end(), args.begin(), args.end());
    if (args.front() == "ls-remote" || args.front() == "fetch" || args.front() == "push")
    {
        return Remote(cmd);
    }
    return RunGit(cmd, input);
}

std::string Repository::Checked(const Command& args, std::string_view input) const
{
    auto result = Call(args, input);
    if (result.status)
    {
        throw GitFailure(result, args.front());
    }
    return std::move(result.output);
}

namespace
{
Index ParseRefs(std::string output)
{
    std::istringstream input(std::move(output));
    Index refs;
    bool any = false;
    for (std::string id, name; input >> id >> name;)
    {
        any = true;
        if (Managed(name))
        {
            Require(Oid(id));
            refs.emplace(name, id);
        }
    }
    // 空目标允许初始化。非空目标必须已经包含本协议的身份分支，不能接管普通项目。
    if (any && !refs.contains(mainRef))
    {
        throw Error(7, "FOREIGN_REPOSITORY", "非空目标缺少 ATRIBOX 数据分支，拒绝写入");
    }
    return refs;
}
} // namespace

Index Repository::Refs() const
{
    return ParseRefs(Checked(ArgsOf("ls-remote", "--refs", location_)));
}

Index Repository::Fetch(const std::string& tag, bool mainOnly)
{
    Index refs;
    if (FromUtf8(location_).is_absolute())
    {
        OpenCache(BareFormat(location_));
        refs = Refs();
    }
    else
    {
        // 先协商再选择缓存，复用同一次 ls-remote 结果。旧协议未声明格式时默认为 SHA-1。
        std::string format;
        auto remote =
            Remote(ArgsOf("-c", "protocol.ext.allow=never", "ls-remote", "--refs", location_), &format);
        if (remote.status)
        {
            throw GitFailure(remote, "ls-remote");
        }
        refs = ParseRefs(std::move(remote.output));
        if (!refs.empty())
        {
            format = refs.at(mainRef).size() == 64 ? "sha256" : "sha1";
        }
        OpenCache(format.empty() ? "sha1" : format);
    }
    if (!tag.empty() && !refs.contains(tag))
    {
        throw Error(3, "TAG_NOT_FOUND", "指定版本没有这个快照标签");
    }
    if (!refs.empty())
    {
        auto args = ArgsOf("fetch", "--no-tags", "--no-write-fetch-head", "--no-recurse-submodules",
                           location_, "+refs/heads/main:refs/cache/main");
        // 导入作品和调整统计只需要 main，不拉取玩家的存档对象。
        if (!mainOnly)
        {
            args.emplace_back(tag.empty() ? "+refs/tags/saves/*:refs/cache/tags/*"
                                          : "+" + tag + ":refs/cache/selected");
        }
        if (!mainOnly && tag.empty() && refs.contains(savesRef))
        {
            args.emplace_back("+refs/heads/saves:refs/cache/saves");
        }
        const auto reply = Call(args);
        if (Refs() != refs)
        {
            Changed();
        }
        if (reply.status)
        {
            throw GitFailure(reply, "fetch");
        }
    }
    return refs;
}

std::string Repository::CommitFiles(const Index& edits, const std::string& parent) const
{
    // 一条本地对象流构造所有变更和子树，避免每个作品启动多次 Git。临时引用不参与发布。
    Require(!edits.empty() && (parent.empty() || Oid(parent)));
    std::string stream = "commit refs/cache/plan\nmark :1\ncommitter AtriBox <local@atribox.invalid> now\n"
                         "data 8\nAtriBox\n";
    if (!parent.empty())
    {
        stream += "from " + parent + "\n";
    }
    else
    {
        stream += "deleteall\n";
    }
    for (const auto& [path, data] : edits)
    {
        Require(!path.empty() &&
                path.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-./") == path.npos);
        stream += "M 100644 inline " + path + "\ndata " + std::to_string(data.size()) + "\n";
        stream += data;
        stream += '\n';
    }
    stream += "\nget-mark :1\nreset refs/cache/plan\n\ndone\n";
    return Object(Checked(ArgsOf("fast-import", "--quiet", "--date-format=now", "--done"), stream));
}

std::string Repository::Blob(std::string_view bytes) const
{
    return Object(Checked(ArgsOf("hash-object", "--no-filters", "-w", "--stdin"), bytes));
}

std::string Repository::Read(const std::string& oid) const
{
    Require(Oid(oid));
    return Checked(ArgsOf("cat-file", "blob", oid));
}

Index Repository::ReadBlobs(const Index& files) const
{
    // 一次读取一批小清单，避免每个作品、版本都启动一个 Git 进程。
    Index result;
    for (auto it = files.begin(); it != files.end();)
    {
        auto first = it;
        std::string input;
        for (int n = 0; it != files.end() && n < 256; ++n, ++it)
        {
            Require(Oid(it->second));
            input += it->second + '\n';
        }
        const auto bytes = Checked(ArgsOf("cat-file", "--batch"), input);
        std::string_view remaining(bytes);
        for (; first != it; ++first)
        {
            const auto prefix = first->second + " blob ";
            const auto end = remaining.find('\n');
            Require(remaining.starts_with(prefix) && end != remaining.npos);
            std::size_t size = 0;
            auto number = std::from_chars(remaining.data() + prefix.size(), remaining.data() + end, size);
            Require(number.ec == std::errc() && number.ptr == remaining.data() + end);
            remaining.remove_prefix(end + 1);
            Require(size < remaining.size() && remaining[size] == '\n');
            result.emplace(first->first, remaining.substr(0, size));
            remaining.remove_prefix(size + 1);
        }
        Require(remaining.empty());
    }
    return result;
}

std::string Repository::UpdateTree(const std::string& root, const Index& changes) const
{
    // main 只新增或更新文件。沿变化路径重建树，直接复用其他作品和月份的子树。
    if (changes.empty())
    {
        return root;
    }
    if (root.empty())
    {
        return Tree(changes);
    }
    Index files, children;
    for (const auto& [path, value] : Children(root))
    {
        if (path.ends_with('/'))
        {
            children.emplace(path.substr(0, path.size() - 1), value);
        }
        else
        {
            files.emplace(path, value);
        }
    }
    std::map<std::string, Index> nested;
    for (const auto& [path, id] : changes)
    {
        const auto slash = path.find('/');
        if (slash == path.npos)
        {
            files[path] = id;
        }
        else
        {
            nested[path.substr(0, slash)].emplace(path.substr(slash + 1), id);
        }
    }
    for (const auto& [name, edits] : nested)
    {
        children[name] = UpdateTree(Lookup(children, name), edits);
    }
    return Tree(files, children);
}

Index Repository::List(const std::string& tree, bool recursive) const
{
    Require(Oid(tree));
    const auto bytes = Checked(ArgsOf("ls-tree", recursive ? "-rz" : "-z", tree));
    Index result;
    for (std::size_t i = 0; i < bytes.size();)
    {
        const auto tab = bytes.find('\t', i);
        const auto end = bytes.find('\0', i);
        Require(end != std::string::npos && tab < end && tab > i + 12);
        const auto header = bytes.substr(i, 12);
        const auto id = bytes.substr(i + 12, tab - i - 12);
        Require(Oid(id) && (header == "100644 blob " || (!recursive && header == "040000 tree ")));
        auto name = bytes.substr(tab + 1, end - tab - 1);
        if (header == "040000 tree ")
        {
            name += '/';
        }
        Require(result.emplace(name, id).second);
        i = end + 1;
    }
    return result;
}

Index Repository::Files(const std::string& tree) const
{
    return List(tree, true);
}

Index Repository::Children(const std::string& tree) const
{
    return List(tree, false);
}

std::string Repository::Tree(const Index& files, const Index& children) const
{
    std::map<std::string, Index> nested;
    std::string input;
    auto append = [&](const std::string& name, const std::string& oid, bool directory)
    {
        RequireComponent(name);
        Require(Oid(oid) && name != ".git");
        input += (directory ? "040000 tree " : "100644 blob ") + oid + "\t" + name + '\0';
    };
    for (const auto& [path, id] : files)
    {
        const auto slash = path.find('/');
        if (slash == std::string::npos)
        {
            append(path, id, false);
        }
        else
        {
            nested[path.substr(0, slash)].emplace(path.substr(slash + 1), id);
        }
    }
    for (const auto& [name, parts] : nested)
    {
        Require(!files.contains(name) && !children.contains(name));
        append(name, Tree(parts), true);
    }
    for (const auto& [name, id] : children)
    {
        Require(!files.contains(name));
        append(name, id, true);
    }
    return Object(Checked(ArgsOf("mktree", "-z"), input));
}

std::string Repository::Root(const std::string& commit, bool parentless) const
{
    Require(Oid(commit));
    const auto bytes = Checked(ArgsOf("cat-file", "commit", commit));
    const auto header = bytes.substr(0, bytes.find("\n\n"));
    Require(header.starts_with("tree ") && (!parentless || header.find("\nparent ") == std::string::npos));
    return Object(header.substr(5, header.find('\n') - 5));
}

std::string Repository::Commit(const std::string& tree, const std::string& parent) const
{
    Require(Oid(tree) && (parent.empty() || Oid(parent)));
    auto args = ArgsOf("commit-tree", tree);
    if (!parent.empty())
    {
        args.emplace_back("-p");
        args.push_back(parent);
    }
    return Object(Checked(args, "AtriBox\n"));
}

std::uint64_t Repository::Reachable(const Index& refs) const
{
    if (refs.empty())
    {
        return 0;
    }
    std::string input;
    for (const auto& [name, id] : refs)
    {
        Require(Oid(id));
        input += id + "\n";
    }
    return std::stoull(Checked(ArgsOf("rev-list", "--objects", "--disk-usage", "--stdin"), input));
}

std::string Repository::Publish(const Index& old, const Index& changes) const
{
    if (changes.empty())
    {
        return "unchanged";
    }
    auto push = [&](const Index& updates, bool atomic)
    {
        if (updates.empty())
        {
            return true;
        }
        auto args = ArgsOf("push", "--porcelain", "--no-verify", "--no-follow-tags");
        if (atomic)
        {
            args.emplace_back("--atomic");
        }
        for (const auto& [ref, id] : updates)
        {
            Require(Managed(ref) && (id.empty() || Oid(id)));
            args.emplace_back("--force-with-lease=" + ref + ":" + Lookup(old, ref));
        }
        args.push_back(location_);
        for (const auto& [ref, id] : updates)
        {
            args.push_back(id + ":" + ref);
        }
        const auto reply = Call(args);
        // 包括回执丢失和并发成功两种情况，按实际引用决定下一步。
        const auto current = Refs();
        if (Matches(current, updates))
        {
            return true;
        }
        for (const auto& [ref, id] : updates)
        {
            if (Lookup(old, ref) != Lookup(current, ref))
            {
                Changed();
            }
        }
        if (atomic && reply.diagnostic.find("does not support --atomic push") != std::string::npos)
        {
            return false;
        }
        throw GitFailure(reply, "push");
    };
    // 每条快照引用都需要传递独立的旧值和新值。为进程命令行中的仓库路径等参数留出空间。
#ifdef _WIN32
    constexpr std::size_t maxRefs = 96;
#else
    constexpr std::size_t maxRefs = 512;
#endif
    if (changes.size() <= maxRefs && push(changes, true))
    {
        return "atomic";
    }
    Index main, create, aggregate, remove;
    for (const auto& [ref, id] : changes)
    {
        auto& batch = ref == mainRef ? main : ref == savesRef ? aggregate : id.empty() ? remove : create;
        batch.emplace(ref, id);
    }
    const auto tags = [&](Index& pending, bool deleting)
    {
        while (!pending.empty())
        {
            // 每批删除都重新确认汇总，不能让另一设备更新后的标签失去保护。
            if (deleting)
            {
                const auto expected = aggregate.empty() ? Lookup(old, savesRef) : aggregate.at(savesRef);
                if (expected.empty() || Lookup(Refs(), savesRef) != expected)
                {
                    Changed();
                }
            }
            Index batch;
            while (!pending.empty() && batch.size() < maxRefs)
            {
                batch.insert(pending.extract(pending.begin()));
            }
            push(batch, false);
        }
    };
    push(main, false);
    tags(create, false);
    push(aggregate, false);
    tags(remove, true);
    return "staged";
}
} // namespace atri::sync
