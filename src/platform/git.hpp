#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace atri
{
enum class GitAuth
{
    System,
    GitHubCli,
    SystemFallback
};

struct GitReply
{
    int status;
    std::string output;
    std::string diagnostic;
    GitAuth auth = GitAuth::System;
};

// 仅供 Git 后端调用。诊断可能含远端地址，不能直接写入日志或返回到客户端。
bool GitAvailable();
std::string GitHubHelper();
GitReply RunGit(const std::vector<std::string>& arguments, std::string_view input = "",
                const std::string& httpsProxy = {}, std::string* objectFormat = nullptr);
} // namespace atri
