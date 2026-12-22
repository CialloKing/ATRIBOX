#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace atri
{
struct GitReply
{
    int status;
    std::string output;
    std::string diagnostic;
};

// 仅供 Git 后端调用。诊断可能含远端地址，不能直接写入日志或返回到客户端。
bool GitAvailable();
GitReply RunGit(const std::vector<std::string>& arguments, std::string_view input = "");
} // namespace atri
