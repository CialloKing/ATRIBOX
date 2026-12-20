#include "application/saves.hpp"
#include "commands.hpp"
#include "core/path.hpp"

#include <fstream>

namespace atri::cli
{
namespace
{
struct Rules
{
    std::string installation, file;
    std::int64_t revision = 0;
    bool preview = false, confirmed = false;

    Json Run(const Library& library, const std::string& action) const
    {
        const Saves saves(library.File());
        if (action == "import")
        {
            const auto path = FromUtf8(file);
            if (!std::filesystem::is_regular_file(path) || std::filesystem::file_size(path) > 1024 * 1024)
            {
                throw Error(2, "INVALID_RULE_FILE", "请选择不超过 1 MiB 的 JSON 规则文件");
            }
            std::ifstream stream(path, std::ios::binary);
            const auto rules = Json::parse(stream, nullptr, false);
            if (!rules.is_object())
            {
                throw Error(11, "INVALID_DOCUMENT", "无法解析 JSON 规则");
            }
            return Unwrap(saves.Configure(installation, rules, revision, preview, confirmed));
        }
        auto result = Unwrap(saves.Rules(installation, action == "detect"));
        if (action == "export")
        {
            if (result.at("rules").is_null())
            {
                throw Error(3, "RULE_NOT_FOUND", "没有已确认的规则");
            }
            return result.at("rules");
        }
        return result;
    }
};
} // namespace

void RegisterSaves(CLI::App& app, Command& command)
{
    const auto rules = std::make_shared<Rules>();
    auto* group = app.add_subcommand("rule", "检测和管理存档位置")->require_subcommand(1, 1);
    group->add_subcommand("detect", "列出可能的存档位置，不确认任何路径");
    group->add_subcommand("show", "查看已确认规则和实际位置");
    group->add_subcommand("export", "输出当前 JSON 规则");
    auto* load = group->add_subcommand("import", "预览或确认规则");
    load->add_option("--file", rules->file)->required();
    load->add_option("--if-revision", rules->revision, "作品修订")->required()->check(CLI::PositiveNumber);
    auto* dry = load->add_flag("--dry-run", rules->preview);
    load->add_flag("--yes", rules->confirmed)->excludes(dry);
    for (auto* sub : group->get_subcommands(nullptr))
    {
        sub->add_option("--installation", rules->installation)->required();
        BindCommand(sub, rules, command);
    }
}
} // namespace atri::cli
