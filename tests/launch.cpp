#include "application/launch.hpp"
#include "application/library.hpp"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace atri;

namespace
{
template <class T> T Value(Result<T> result)
{
    if (const auto* error = std::get_if<Error>(&result))
    {
        throw std::runtime_error(error->code + " " + error->message);
    }
    return std::get<T>(std::move(result));
}

void Require(bool condition, const std::string& message)
{
    if (!condition)
    {
        throw std::runtime_error(message);
    }
}

class TemporaryDirectory
{
  public:
    TemporaryDirectory()
    {
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = fs::canonical(fs::temp_directory_path()) / ("atribox-launch-" + std::to_string(suffix));
        if (!fs::create_directory(path_))
        {
            throw std::runtime_error("cannot create isolated launch test directory");
        }
    }

    ~TemporaryDirectory()
    {
        std::error_code error;
        fs::remove_all(path_, error);
    }

    const fs::path& Path() const
    {
        return path_;
    }

  private:
    fs::path path_;
};

class ChildProcess
{
  public:
    explicit ChildProcess(std::uint32_t pid) : pid_(static_cast<pid_t>(pid))
    {
    }

    ~ChildProcess()
    {
        if (pid_ <= 0)
        {
            return;
        }
        kill(pid_, SIGTERM);
        int status = 0;
        while (waitpid(pid_, &status, 0) < 0 && errno == EINTR)
        {
        }
    }

  private:
    pid_t pid_;
};

void CheckLaunch(const fs::path& fixture)
{
    TemporaryDirectory root;
    Library library(root.Path() / "atri.db");
    const auto game = Value(library.Add("受控启动", "测试版", fixture));

    LaunchRequest request;
    request.preview = true;
    const auto preview = Value(Launch(library, game.id, request));
    Require(Value(library.Show(game.id)).status == "unplayed" && preview.preset_id == "direct" &&
                !preview.preset_review.empty() && !preview.pid && preview.state == RunState::Idle,
            "launch preview did not bind the direct executable");

    request.preview = false;
    request.confirmed = true;
    request.installation_id = preview.installation.id;
    request.expected_revision = preview.revision;
    request.preset_id = preview.preset_id;
    request.preset_review = preview.preset_review;
    const auto launched = Value(Launch(library, game.id, request));
    Require(launched.pid && launched.state == RunState::Starting && !launched.monitoring,
            "confirmed launch did not return its process");
    ChildProcess child(*launched.pid);
    Require(Value(library.Show(game.id, launched.revision)).status == "playing",
            "launch should update the game status and revision");
    request.expected_revision = launched.revision;
    Require(std::get<RunState>(GameState(library, preview.installation.id)) == RunState::Running,
            "running process was not matched to its installation");
    const auto duplicate = Launch(library, game.id, request);
    Require(std::get_if<Error>(&duplicate) && std::get<Error>(duplicate).code == "GAME_RUNNING",
            "duplicate launch was not blocked");
}
} // namespace

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        return 2;
    }
    try
    {
        CheckLaunch(fs::canonical(argv[1]));
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
