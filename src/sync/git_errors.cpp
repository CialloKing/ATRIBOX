#include "sync/git_errors.hpp"

#include "core/path.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace atri::sync
{
namespace
{
struct Issue
{
    const char* code;
    const char* hint;
    int status;
    bool retryable = false;
    std::array<std::string_view, 8> patterns = {};
};

// 只把已知原因映射为固定提示。Git 原文可能含私人地址、账号、路径或服务端任意文本。
// 具体原因优先于通用 HTTP 状态和推送拒绝信息。
const Issue issues[] = {
    {"GIT_UNAVAILABLE", "未能启动系统 Git。请检查安装和 PATH，使用 GitHub CLI 同步也需要 Git。", 3},
    {"GIT_IO_FAILED", "无法读写 Git 临时数据，请核对磁盘空间和权限。", 9},
    {"GIT_OUTPUT_LIMIT", "Git 单次输出超过 64 MiB，请检查远端对象大小。", 11},
    // Git 报告格式不匹配后还会追加断连或钩子拒绝信息，优先保留最初的原因。
    {"GIT_OBJECT_FORMAT_MISMATCH",
     "本机 Git 缓存与远端仓库的对象格式不匹配（SHA-1 / SHA-256）。请重新预览同步，若仍失败请检查系统 Git "
     "版本和目标地址。",
     7,
     false,
     {"does not support this repository's hash algorithm", "mismatched algorithms: client",
      "mismatched object format", "cannot reinitialize repository with different hash"}},
    {"GIT_SSH_HOST_CHANGED",
     "SSH 主机密钥已变化。请向仓库管理员核实新指纹后再更新 known_hosts。",
     5,
     false,
     {"remote host identification has changed", "has changed and you have requested strict checking"}},
    {"GIT_SSH_HOST_UNVERIFIED",
     "SSH 无法验证主机身份。请核实主机指纹并在本机完成首次连接。",
     5,
     false,
     {"host key verification failed"}},
    {"GIT_SSH_ALGORITHM",
     "本机和服务器没有共同支持的 SSH 主机密钥算法。请检查两端的 SSH 版本和配置。",
     5,
     false,
     {"no matching host key type found"}},
    {"GIT_SSH_KEY_REJECTED",
     "SSH 公钥认证失败。请检查 SSH 代理加载的密钥和仓库账号绑定的公钥。",
     5,
     false,
     {"permission denied (publickey", "no supported authentication methods available"}},
    {"GIT_SSO_REQUIRED",
     "组织要求单点登录。请为当前账号的凭据授权访问该组织。",
     5,
     false,
     {"saml sso", "saml single sign-on", "saml enforcement"}},
    {"GIT_PROXY_AUTH_REQUIRED",
     "代理要求身份验证（HTTP 407）。请更新系统 Git 的代理凭据。",
     5,
     false,
     {"returned error: 407", "response 407", "proxy authentication required", "http 407"}},
    {"GIT_PROXY_UNRESOLVED",
     "无法解析代理服务器地址。请检查 Git 代理的主机名和 DNS。",
     8,
     true,
     {"could not resolve proxy"}},
    {"GIT_PROXY_TUNNEL_FAILED",
     "代理无法建立 HTTPS 隧道。请检查代理端口和目标站点的放行规则。",
     8,
     true,
     {"connect tunnel failed", "from proxy after connect", "proxy connect aborted"}},
    {"GIT_DNS_FAILED",
     "无法解析仓库主机名。请核对域名和 DNS 设置。",
     8,
     true,
     {"could not resolve host", "name or service not known", "temporary failure in name resolution"}},
    {"GIT_TLS_CERTIFICATE",
     "仓库服务器证书验证失败。请检查系统时间、证书链和代理的受信任根证书。",
     5,
     false,
     {"ssl certificate problem", "certificate verify failed", "server certificate verification failed",
      "certificate subject name", "sec_e_untrusted_root", "sec_e_cert_expired", "cert_e_",
      "ssl peer certificate"}},
    {"GIT_TLS_FAILED",
     "与仓库的 TLS 握手失败。请检查 HTTPS 代理和 TLS 配置。",
     8,
     true,
     {"ssl_connect", "tls handshake", "schannel:", "gnutls_handshake", "ssl routines"}},
    {"GIT_RATE_LIMITED",
     "远端限制了请求频率。请等待限流解除后再同步。",
     8,
     true,
     {"rate limit", "returned error: 429", "http 429", "too many requests"}},
    {"GIT_RULE_VIOLATION",
     "推送违反仓库规则。请在仓库规则集中核对被阻止的分支或标签操作。",
     5,
     false,
     {"gh013", "repository rule violations", "push protection"}},
    {"GIT_PROTECTED_BRANCH",
     "远端分支保护阻止更新。请核对数据仓库 main 和 saves 分支的写入规则。",
     5,
     false,
     {"gh006", "protected branch"}},
    {"GIT_PROTECTED_TAG",
     "快照标签受保护。请核对数据仓库对 saves/ 标签的创建和删除限制。",
     5,
     false,
     {"protected tag"}},
    {"GIT_FILE_TOO_LARGE",
     "远端拒绝了超出单文件限制的对象。请检查存档大小并排除不需要的文件。",
     8,
     false,
     {"gh001", "exceeds github's file size limit", "large files detected"}},
    {"GIT_PUSH_TOO_LARGE",
     "推送包超过远端或代理的大小上限。请分批选择作品或检查上传限制。",
     8,
     false,
     {"returned error: 413", "http 413", "pack exceeds maximum allowed size", "request entity too large"}},
    {"GIT_REPOSITORY_NOT_FOUND",
     "仓库不存在或当前账号不可见。请核对仓库所有者、名称和私有仓库读取权限。",
     3,
     false,
     {"repository not found", "returned error: 404", "http 404", "does not appear to be a git repository",
      "' not found"}},
    {"GIT_WRITE_DENIED",
     "当前账号不能写入仓库。请确认协作者权限和令牌的仓库内容写入权限。",
     5,
     false,
     {"write access to repository not granted", "not allowed to push", "read-only repository"}},
    {"GIT_AUTH_FAILED",
     "服务器拒绝了系统 Git 的登录凭据。请在凭据管理器中更新该站点的授权。",
     5,
     false,
     {"authentication failed", "returned error: 401", "http 401", "invalid username or token"}},
    {"GIT_FORBIDDEN",
     "服务器拒绝访问（HTTP 403）。请检查当前账号的仓库读取权限和组织访问策略。",
     5,
     false,
     {"returned error: 403", "http 403"}},
    {"GIT_CREDENTIAL_REQUIRED",
     "系统 Git 未提供 HTTPS 凭据。请先在本机配置该站点的 Git 凭据助手。",
     5,
     false,
     {"terminal prompts disabled", "could not read username", "could not read password"}},
    {"GIT_HOOK_REJECTED",
     "远端接收钩子拒绝推送。请联系仓库管理员核对服务端检查规则。",
     8,
     false,
     {"pre-receive hook declined", "hook declined"}},
    {"GIT_CONNECTION_REFUSED",
     "仓库连接被拒绝。请检查目标端口是否开放、服务是否启动。",
     8,
     true,
     {"connection refused", "actively refused"}},
    {"GIT_NETWORK_UNREACHABLE",
     "无法到达仓库所在网络。请检查网络连接、VPN 和路由。",
     8,
     true,
     {"network is unreachable", "no route to host", "network is down"}},
    {"GIT_SERVER_ERROR",
     "远端服务或网关出现错误。请稍后重试并检查托管服务状态。",
     8,
     true,
     {"returned error: 5", "http 5", "bad gateway", "service unavailable"}},
    {"GIT_DISK_FULL",
     "Git 写入空间不足。请检查档案缓存和临时目录所在磁盘的剩余空间。",
     9,
     false,
     {"no space left on device", "disk full", "not enough space on the disk"}},
    {"GIT_CACHE_LOCKED",
     "Git 缓存被占用。请等待其他同步结束后再试。",
     9,
     true,
     {"another git process", ".lock': file exists", "cannot lock ref"}},
    {"GIT_FILE_ACCESS_DENIED",
     "系统拒绝访问 Git 文件。请检查本地仓库和缓存目录的读写权限。",
     5,
     false,
     {"insufficient permission for adding an object", "permission denied", "access is denied"}},
    // 服务端报错或本机写入失败时，Git 也可能在最后补充断连或提前 EOF。
    {"GIT_CONNECTION_LOST",
     "传输途中连接中断。请检查网络稳定性，重新预览并核对远端状态。",
     8,
     true,
     {"connection reset", "remote end hung up", "early eof", "unexpected disconnect",
      "empty reply from server", "connection was aborted", "broken pipe", "stream was reset"}},
    {"GIT_CONNECTION_FAILED",
     "无法连接仓库服务器。请检查地址、端口和防火墙设置。",
     8,
     true,
     {"failed to connect", "couldn't connect to server", "could not connect"}},
    {"GITHUB_LOGIN_REQUIRED",
     "GitHub CLI 和系统 Git 均未提供登录凭据。请运行 gh auth login --hostname github.com。", 5},
    {"GITHUB_AUTH_FAILED",
     "GitHub 拒绝了 GitHub CLI 的登录凭据。请用 gh auth status --hostname github.com "
     "核对当前账号并重新登录。",
     5},
    {"GIT_TIMEOUT", "读取远端引用超时。请检查网络或代理后重新检查目标。", 15, true},
    {"GIT_FETCH_TIMEOUT", "下载 Git 数据超时。请检查连接和可用带宽后重试。", 15, true},
    {"GIT_PUSH_TIMEOUT", "推送超时，未能确认远端更新。请先核对远端状态再同步。", 15, true},
    {"GIT_LOCAL_TIMEOUT", "本机 Git 命令超时。请检查缓存所在磁盘的响应和占用情况。", 15, true},
    {"GIT_REMOTE_UNAVAILABLE", "Git 无法列出远端引用。请用系统 Git 检查仓库地址是否可访问。", 8, true},
    {"GIT_FETCH_FAILED", "Git 无法下载远端对象。请检查数据分支、标签和对象完整性。", 8, true},
    {"GIT_PUSH_REJECTED", "推送后远端引用未按计划更新。请检查仓库接收策略，再重新预览。", 8},
    {"GIT_INIT_FAILED", "无法初始化本机 Git 裸仓库缓存。请检查档案目录写权限和 Git 版本。", 9},
    {"GIT_IMPORT_FAILED", "Git 无法批量写入作品和会话。请检查本地对象库和磁盘空间。", 11},
    {"GIT_BLOB_FAILED", "Git 无法写入数据对象。请检查本机缓存目录的写入权限。", 11},
    {"GIT_TREE_READ_FAILED", "无法列出 Git 目录树。请核对远端树对象是否完整。", 11},
    {"GIT_TREE_WRITE_FAILED", "无法建立 Git 目录树。请检查本机缓存中引用的对象是否完整。", 11},
    {"GIT_COMMIT_FAILED", "无法生成 Git 提交。请检查本机缓存中的目录树和父提交。", 11},
    {"GIT_STATS_FAILED", "无法计算 Git 占用空间。请检查引用指向的对象是否可读。", 11},
    {"GIT_OBJECT_FAILED", "无法读取指定的 Git 对象。请核对本机缓存和远端对象的完整性。", 11},
};

const Issue* Lookup(std::string_view code)
{
    const auto* issue = std::ranges::find(issues, code, &Issue::code);
    return issue == std::end(issues) ? nullptr : issue;
}

std::string_view Reason(const GitReply& reply, std::string_view operation)
{
    // push --porcelain 的拒绝原因也可能只出现在 stdout。
    auto text = FoldAscii(reply.diagnostic);
    if (operation == "push")
    {
        text += FoldAscii(reply.output);
    }
    const auto has = [&](std::string_view term)
    {
        return !term.empty() && text.find(term) != std::string::npos;
    };
    if (reply.status < 0 || has("timed out") || has("timeout was reached") || has("operation timeout"))
    {
        return operation == "push"        ? "GIT_PUSH_TIMEOUT"
               : operation == "fetch"     ? "GIT_FETCH_TIMEOUT"
               : operation == "ls-remote" ? "GIT_TIMEOUT"
                                          : "GIT_LOCAL_TIMEOUT";
    }
    for (const auto& issue : issues)
    {
        const std::string_view code = issue.code;
        if (code == "GIT_WRITE_DENIED" && has("permission to ") && has(" denied to "))
        {
            return code;
        }
        if (!std::ranges::any_of(issue.patterns, has))
        {
            continue;
        }
        if (operation == "push" && code == "GIT_FORBIDDEN")
        {
            return "GIT_WRITE_DENIED";
        }
        if (reply.auth == GitAuth::GitHubCli && code == "GIT_AUTH_FAILED")
        {
            return "GITHUB_AUTH_FAILED";
        }
        if (reply.auth != GitAuth::System && code == "GIT_CREDENTIAL_REQUIRED")
        {
            return "GITHUB_LOGIN_REQUIRED";
        }
        return code;
    }
    constexpr std::pair<std::string_view, std::string_view> defaults[] = {
        {"ls-remote", "GIT_REMOTE_UNAVAILABLE"}, {"fetch", "GIT_FETCH_FAILED"},
        {"push", "GIT_PUSH_REJECTED"},           {"init", "GIT_INIT_FAILED"},
        {"fast-import", "GIT_IMPORT_FAILED"},    {"hash-object", "GIT_BLOB_FAILED"},
        {"ls-tree", "GIT_TREE_READ_FAILED"},     {"mktree", "GIT_TREE_WRITE_FAILED"},
        {"commit-tree", "GIT_COMMIT_FAILED"},    {"rev-list", "GIT_STATS_FAILED"}};
    for (const auto& [name, code] : defaults)
    {
        if (operation == name)
        {
            return code;
        }
    }
    return "GIT_OBJECT_FAILED";
}
} // namespace

bool MissingGitHubCredentials(const GitReply& reply)
{
    if (reply.status <= 0 || reply.auth != GitAuth::GitHubCli)
    {
        return false;
    }
    // 仅认 Git 自身的最后一行，不将远端消息或已被拒绝的登录视为缺少凭据。
    std::string_view diagnostic = reply.diagnostic;
    diagnostic = diagnostic.substr(0, diagnostic.find_last_not_of("\r\n") + 1);
    const auto last = diagnostic.substr(diagnostic.rfind('\n') + 1);
    return last.ends_with("terminal prompts disabled") &&
           (last.starts_with("fatal: could not read Username for 'https://github.com") ||
            last.starts_with("fatal: could not read Password for 'https://")) &&
           Reason(reply, {}) == "GITHUB_LOGIN_REQUIRED";
}

Error GitFailure(const GitReply& reply, std::string_view operation)
{
    const auto* issue = Lookup(Reason(reply, operation));
    if (!issue)
    {
        return Error(1, "GIT_UNKNOWN_ERROR", "Git 返回未识别的错误，请检查本机 Git 版本。");
    }
    return Error(issue->status, issue->code, issue->hint, issue->retryable);
}

std::string GitHint(std::string_view code)
{
    const auto* issue = Lookup(code);
    return issue ? issue->hint : "";
}
} // namespace atri::sync
