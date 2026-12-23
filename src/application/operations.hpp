#pragma once

#include <string_view>

namespace atri
{
// 多个入口共用操作名、帮助文案和自动化权限。桌面只调用已有界面动作，不代替助手发起请求。
struct Operation
{
    std::string_view id;
    const char* description;
    const char* permission;
};

inline const Operation* FindOperation(std::string_view id)
{
    // clang-format off
    static constexpr Operation operations[] =
    {
        Operation("game.list", "列出作品", "read"),
        Operation("game.search", "离线搜索标题、别名、拼音、来源 ID 及相关资料", "read"),
        Operation("game.add", "登记作品，可选本机程序", "write"),
        Operation("game.update", "修改标题或游玩状态", "write"),
        Operation("game.install", "为已有作品登记本机程序，不复制文件", "write"),
        Operation("game.relocate", "更新已移动的程序路径，保留安装实例和版本", "approval"),
        Operation("game.unlink", "解除指定本机安装关联及其配置，保留文件、版本和历史", "approval"),
        Operation("game.remove", "移出游戏库，保留磁盘文件", "approval"),
        Operation("game.launch", "预览或确认启动本机已登记的程序", "approval"),
        Operation("library.scan", "只读扫描指定位置，按目录或 Steam AppID 返回候选作品和程序", "read"),
        Operation("metadata.show", "离线查看来源、锁定和有效字段", "read"),
        Operation("review.show", "读取个人记录", "read"),
        Operation("save.list", "查看版本的快照时间线", "read"),
        Operation("rule.observe", "在游戏目录内采样文件大小和时间，比较两次采样的新增与变化", "read"),
        Operation("session.list", "列出会话", "read"),
        Operation("route.list", "按作品列出，默认隐藏剧透", "read"),
        Operation("screenshot.list", "按作品列出，默认隐藏剧透", "read"),
        Operation("stats.year", "年度统计和当前存储占用", "read"),
        Operation("stats.storage", "按可见作品统计本机存储占用", "read"),
        Operation("stats.transfers", "按日期和同步目标查询传输流量与重试", "read"),
    };
    // clang-format on
    for (const auto& operation : operations)
    {
        if (operation.id == id)
        {
            return &operation;
        }
    }
    return nullptr;
}
} // namespace atri
