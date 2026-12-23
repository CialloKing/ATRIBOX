#include "application/journal.hpp"
#include "application/privacy.hpp"
#include "application/statistics.hpp"
#include "commands.hpp"
#include "core/content.hpp"
#include "core/path.hpp"

#include <fstream>
#include <iostream>

namespace atri::cli
{
namespace
{
struct JournalOptions
{
    std::string game;
    std::int64_t revision = 0;
    bool reveal = false, confirmed = false, background = false, pictures = false;
    Route route;
    Json Run(const Library& library, const std::string& action) const
    {
        Journal journal(library.File());
        if (action == "list")
        {
            return Unwrap(pictures ? journal.Gallery(game, reveal) : journal.Routes(game, reveal));
        }
        if (pictures)
        {
            if (action == "link" || action == "unlink")
            {
                return Unwrap(journal.Link(game, revision, route.id, route.snapshot));
            }
            return Unwrap(journal.Mark(game, revision, route.id, route.spoiler, background));
        }
        return Unwrap(journal.Edit(game, revision, route, action == "remove", confirmed));
    }
};

struct ReviewOptions
{
    std::string game;
    std::int64_t revision = 0;
    Review review;
    bool clear = false;

    Json Run(const Library& library, const std::string& action) const
    {
        const Journal journal(library.File());
        if (action == "show")
        {
            return Unwrap(journal.Personal(game));
        }
        if (!clear && !review.rating && review.tags.empty() && review.note.empty() && review.comment.empty())
        {
            throw Error(2, "EMPTY_REVIEW", "清空个人记录请明确指定 --clear");
        }
        return Unwrap(journal.SetPersonal(game, revision, review));
    }
};

void ReviewCommands(CLI::App& app, Command& command)
{
    auto* group = app.add_subcommand("review", "作品级个人评分、标签、短评和笔记")->require_subcommand(1, 1);
    auto args = std::make_shared<ReviewOptions>();
    auto* show = AddOperation(group, "show");
    auto* set = group->add_subcommand("set", "完整替换个人记录，未指定的字段将清空");
    set->add_option("--if-revision", args->revision)->required()->check(CLI::PositiveNumber);
    auto* clear = set->add_flag("--clear", args->clear, "清空整条个人记录");
    set->add_option("--rating", args->review.rating, "1 到 10，0 为未评分")
        ->check(CLI::Range(0, 10))
        ->excludes(clear);
    set->add_option("--tag", args->review.tags, "个人标签，可重复")->excludes(clear);
    set->add_option("--note", args->review.note, "作品笔记")->excludes(clear);
    set->add_option("--comment", args->review.comment, "作品短评，与私人笔记分开保存")->excludes(clear);
    show->add_option("--game", args->game)->required();
    set->add_option("--game", args->game)->required();
    BindCommand(show, args, command);
    BindCommand(set, args, command);
}

struct PrivateOptions
{
    PrivacyRequest request;
    Json Run(const Library& library, const std::string& action)
    {
        request.action = action;
        // 口令不经过命令行、任务参数或可继承的环境变量。
        std::string password;
        std::getline(std::cin, password);
        return Unwrap(Privacy(library.File(), request, password));
    }
};

struct ReportOptions
{
    YearFilter filter;
    bool scan = false;
    std::string format, output, remote;

    Json Run(const Library& library, const std::string& action) const
    {
        if (action == "storage")
        {
            return Unwrap(StorageReport(library, filter, scan));
        }
        if (action == "transfers")
        {
            return Unwrap(TransferReport(library, filter, remote));
        }
        auto report = Unwrap(Statistics(library, filter));
        if (action == "year")
        {
            return report;
        }
        const auto text = FormatReport(report, format);
        const auto path = std::filesystem::absolute(FromUtf8(output));
        CheckPath(path);
        if (std::filesystem::exists(path))
        {
            throw Error(7, "DESTINATION_EXISTS", "请选择尚不存在的报告文件");
        }
        std::ofstream out(path, std::ios::binary);
        out << text;
        out.close();
        if (!out)
        {
            throw Error(9, "FILE_ACCESS_FAILED", "无法写入报告");
        }
        Json result;
        result["file"] = Utf8(path);
        result["bytes"] = text.size();
        return result;
    }
};

void JournalCommands(CLI::App* group, Command& command, bool pictures)
{
    const auto args = std::make_shared<JournalOptions>();
    args->pictures = pictures;
    auto* list = AddOperation(group, "list");
    list->add_flag("--reveal", args->reveal, "本机明确展开剧透");
    if (pictures)
    {
        auto* mark = group->add_subcommand("mark", "替换剧透与背景标记");
        mark->add_option("--id", args->route.id)->required();
        mark->add_flag("--background", args->background);
        mark->add_flag("--spoiler", args->route.spoiler);
        auto* link = group->add_subcommand("link", "关联同一作品的快照");
        link->add_option("--id", args->route.id)->required();
        link->add_option("--snapshot", args->route.snapshot)->required();
        group->add_subcommand("unlink", "只解除快照关联，保留图片和存档")
            ->add_option("--id", args->route.id)
            ->required();
    }
    else
    {
        auto* edit = group->add_subcommand("set", "新增路线，提供 ID 时完整替换");
        edit->add_option("--id", args->route.id);
        edit->add_option("--name", args->route.name)->required();
        edit->add_option("--status", args->route.status, "unplayed/playing/completed/paused/dropped");
        edit->add_option("--date", args->route.date, "YYYY-MM-DD");
        edit->add_option("--rating", args->route.rating, "0 表示未评分")->check(CLI::Range(0, 10));
        edit->add_option("--note", args->route.note);
        edit->add_option("--snapshot", args->route.snapshot);
        edit->add_flag("--spoiler", args->route.spoiler);
        edit->add_flag("--yes", args->confirmed, "确认通关");
        auto* remove = group->add_subcommand("remove", "删除一条路线");
        remove->add_option("--id", args->route.id)->required();
        remove->add_flag("--yes", args->confirmed);
    }
    for (auto* sub : group->get_subcommands(nullptr))
    {
        sub->add_option("--game", args->game)->required();
        if (sub != list)
        {
            sub->add_option("--if-revision", args->revision, "作品修订")
                ->required()
                ->check(CLI::PositiveNumber);
        }
        BindCommand(sub, args, command);
    }
}
} // namespace

void RegisterJournal(CLI::App& app, Command& command)
{
    ReviewCommands(app, command);
    JournalCommands(app.add_subcommand("route", "路线与笔记")->require_subcommand(1, 1), command, false);
    JournalCommands(app.add_subcommand("screenshot", "本地截图")->require_subcommand(1, 1), command, true);
    auto* stats = app.add_subcommand("stats", "游玩与存储统计")->require_subcommand(1, 1);
    const auto options = std::make_shared<ReportOptions>();
    AddOperation(stats, "year");
    auto* storage = AddOperation(stats, "storage");
    auto* transfers = AddOperation(stats, "transfers");
    transfers->add_option("--remote", options->remote, "仅统计指定同步目标");
    storage->add_flag("--scan", options->scan, "仅本机所有者，扫描安装目录估算本体大小");
    auto* save = stats->add_subcommand("export", "导出已过滤的年度报告");
    save->add_option("--format", options->format, "json/csv/html")->required();
    save->add_option("--output", options->output)->required();
    for (auto* sub : stats->get_subcommands(nullptr))
    {
        if (sub != storage)
        {
            sub->add_option("--year", options->filter.year)->required();
            sub->add_option("--offset-minutes", options->filter.offsetMinutes, "UTC 偏移分钟，默认 0");
        }
        sub->add_option("--exclude", options->filter.exclude, "排除作品 ID，可重复");
        if (sub != transfers)
        {
            sub->add_option("--game", options->filter.game, "仅统计指定作品");
        }
        BindCommand(sub, options, command);
    }
    auto* privacy = app.add_subcommand("privacy", "隐私作品与单独同步权限")->require_subcommand(1, 1);
    const auto local = std::make_shared<PrivateOptions>();
    auto& req = local->request;
    auto* list = privacy->add_subcommand("list", "解锁并查看隐私作品");
    auto* hide = privacy->add_subcommand("hide", "隐藏作品，首次设置口令。不会删除已有远端历史");
    privacy->add_subcommand("unhide", "解除隐藏");
    auto* allow = privacy->add_subcommand("allow", "允许向指定目标同步");
    auto* deny = privacy->add_subcommand("deny", "撤销指定目标的同步权限");
    auto* sync = privacy->add_subcommand("sync", "单独同步获准的隐私作品");
    sync->add_option("--installation", req.installation)->required();
    for (auto* sub : privacy->get_subcommands(nullptr))
    {
        sub->add_flag("--password-stdin", "从标准输入读取一行口令")->required();
        if (sub != list)
        {
            sub->add_option("--game", req.game)->required();
            sub->add_option("--if-revision", req.revision)->required()->check(CLI::PositiveNumber);
            sub->add_flag("--yes", req.confirmed);
        }
        if (sub == sync || sub == hide)
        {
            sub->add_flag("--dry-run", req.preview);
        }
        if (sub == allow || sub == deny || sub == sync)
        {
            sub->add_option("--remote", req.remote)->required();
        }
        BindCommand(sub, local, command);
    }
}
} // namespace atri::cli
