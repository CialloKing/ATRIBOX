#include "application/profile.hpp"
#include "application/worker.hpp"
#include "core/path.hpp"

#include <CLI/CLI.hpp>

#include <iostream>

int main(int argc, char** argv)
{
    CLI::App app("ATRIBOX 用户级后台", "atriboxd");
    argv = app.ensure_utf8(argv);
    bool temporary = false;
    std::string directory;
    auto* selected = app.add_option("--data-dir", directory, "档案目录");
    app.add_flag("--until-idle", temporary, "游戏退出后自动结束");
    CLI11_PARSE(app, argc, argv);
    std::optional<std::filesystem::path> requested;
    if (selected->count())
    {
        requested = atri::FromUtf8(directory);
    }
    const auto profile = atri::DataDirectory(requested);
    if (const auto* error = std::get_if<atri::Error>(&profile))
    {
        std::cerr << error->code << "  " << error->message << '\n';
        return error->exit_code;
    }
    const auto result = atri::RunWorker(std::get<std::filesystem::path>(profile) / "atri.db", !temporary);
    if (const auto* error = std::get_if<atri::Error>(&result))
    {
        std::cerr << error->code << "  " << error->message << '\n';
        return error->exit_code;
    }
    return 0;
}
