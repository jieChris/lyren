#include <malloc.h>
#include <signal.h>
#include <sys/epoll.h>
#ifndef __APPLE__
#include <sys/signalfd.h>
#endif
#include <unistd.h>
#ifdef __APPLE__
#include <fcntl.h>

#include "mac/cocoa.h"
#include "mac/keychain.h"
#endif

#include <filesystem>
#include <fstream>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "app/app.hpp"
#include "app/model/updates.hpp"
#include "app/state.hpp"
#include "core/log.hpp"
#include "gfx/context.hpp"
#include "media/types.hpp"
#include "sys/gnome_extension.hpp"
#include "sys/mpris.hpp"
#include "sys/paths.hpp"

namespace {
    std::optional<std::string> normalize_target(std::string_view arg) {
        if (arg.starts_with("http://") || arg.starts_with("https://") || lyren::parse_share_url(arg).has_value()) {
            return std::string(arg);
        }
        std::error_code ec;
        const std::filesystem::path p = lyren::paths::expand_user_path(arg);
        if (std::filesystem::exists(p, ec)) {
            const auto canon = std::filesystem::weakly_canonical(p, ec);
            return lyren::paths::file_uri(ec ? p.lexically_normal() : canon);
        }
        return std::nullopt;
    }

    bool purge_all_data(lyren::Bus &bus) {
        lyren::cancel_state_writes();
        lyren::GnomeExtension::uninstall_sync(bus);
#ifdef __APPLE__
        const bool signed_out = lymac_keychain_clear() == 0;
#else
        constexpr bool signed_out = true; // the credentials are in the state directory
#endif
        return lyren::paths::remove_user_data_dirs(lyren::paths::user_data_dirs()) && signed_out;
    }
} // namespace

// --debug     debug logging
// --script F  replay synthetic input from F, one command per line (window geometry coordinates):
//             wait MS | move X Y | click X Y [right|double|back|ctrl|shift] | press X Y | release X Y | scroll DY [wheel]
//             key [ctrl+][shift+][alt+]KEYSYM | commit TEXT | preedit TEXT (input method) | shot FILE.png (next frame)
//             exec SHELL-COMMAND | resize W H | quit; "lyrics move|click|press|release|shot …" targets the desktop lyrics
int main(int argc, char **argv) {
    std::vector<std::string> script;
    std::vector<std::string> initial_uris;
    std::optional<lyren::RemoteCommand> remote_cmd;
    bool scripted = false;
    bool purge_cli = false;
    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        if (a == "--help" || a == "-h") {
            std::println("Usage: lyren [--version] [--toggle | --next | --prev | --lyrics | --open URL|PATH | --purge] [--debug] [--script FILE] [URL|PATH...]");
            return 0;
        }
        if (a == "--version" || a == "-v") {
            std::println("lyren {}", lyren::app_version());
            return 0;
        }
        if (a == "--purge") {
            purge_cli = true;
        } else if (a == "--debug") {
            lyren::log::min_level = lyren::log::Level::debug;
        } else if (a == "--toggle") {
            remote_cmd = lyren::RemoteCommand::toggle;
        } else if (a == "--next") {
            remote_cmd = lyren::RemoteCommand::next;
        } else if (a == "--prev" || a == "--previous") {
            remote_cmd = lyren::RemoteCommand::previous;
        } else if (a == "--lyrics") {
            remote_cmd = lyren::RemoteCommand::lyrics;
        } else if (a == "--open") {
            if (i + 1 >= argc) {
                std::println(stderr, "lyren: --open requires a URL or file path");
                return 2;
            }
            std::string_view val = argv[++i];
            if (auto target = normalize_target(val)) {
                initial_uris.push_back(std::move(*target));
            } else {
                std::println(stderr, "lyren: not a recognized URL or existing path: {}", val);
                return 2;
            }
        } else if (a == "--script") {
            if (i + 1 >= argc) {
                std::println(stderr, "lyren: --script requires a file path");
                return 1;
            }
            scripted = true;
            const char *path = argv[++i];
            std::ifstream in(path);
            if (!in) {
                std::println(stderr, "lyren: cannot open script: {}", path);
                return 1;
            }
            for (std::string line; std::getline(in, line);) {
                script.push_back(std::move(line));
            }
        } else if (!a.starts_with('-')) {
            if (auto target = normalize_target(a)) {
                initial_uris.push_back(std::move(*target));
            } else {
                std::println(stderr, "lyren: not a recognized URL or existing path: {}", a);
                return 2;
            }
        } else {
            std::println(stderr, "lyren: unknown option: {}", a);
            return 2;
        }
    }
    if (scripted && script.empty()) {
        return 0;
    }
#ifdef __APPLE__
    if (!scripted) {
        lymac_keychain_enable();
    }
#endif
    if (purge_cli) {
        lyren::Loop loop;
        lyren::Bus bus(loop);
        if (lyren::instance_running(bus)) {
            std::println(stderr, "lyren: another instance is running; quit it first or use Settings -> General -> User data");
            return 1;
        }
        if (!purge_all_data(bus)) {
            std::println(stderr, "lyren: some user data directories could not be removed");
            return 1;
        }
        std::println("lyren: all user data and configuration removed");
        return 0;
    }
    mallopt(M_ARENA_MAX, 2);
#ifdef __APPLE__
    if (!scripted) {
        lymac_app_interactive();
    }
#endif

    // Signals arrive through the loop; threads created later inherit the blocked mask.
    signal(SIGPIPE, SIG_IGN);
    struct sigaction chld{};
    chld.sa_handler = SIG_DFL;
    chld.sa_flags = SA_NOCLDWAIT;
    sigaction(SIGCHLD, &chld, nullptr);
#ifdef __APPLE__
    // No signalfd: the handler writes to a pipe the loop watches.
    static int signal_pipe[2];
    pipe(signal_pipe);
    fcntl(signal_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(signal_pipe[1], F_SETFL, O_NONBLOCK);
    struct sigaction quit_action{};
    quit_action.sa_handler = [](int sig) {
        static_cast<void>(write(signal_pipe[1], &sig, sizeof sig));
    };
    sigaction(SIGINT, &quit_action, nullptr);
    sigaction(SIGTERM, &quit_action, nullptr);
    int sfd = signal_pipe[0];
#else
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    sigprocmask(SIG_BLOCK, &mask, nullptr);
    int sfd = signalfd(-1, &mask, SFD_CLOEXEC | SFD_NONBLOCK);
#endif

    lyren::Loop loop;
    lyren::Bus bus(loop);
    if (remote_cmd) {
        if (!bus.get() || !lyren::send_remote_command(bus, *remote_cmd)) {
            std::println(stderr, "lyren: no running instance responded");
            return 1;
        }
        return 0;
    }
    // One Lyren per session: a second launch brings the running one forward and leaves. Scripted runs never do.
    if (!scripted && bus.get() && lyren::hand_over_to_running(bus, initial_uris)) {
        lyren::log::info("Lyren is already running; brought it forward");
        return 0;
    }

    lyren::ConfigFile config = lyren::load_config();
    lyren::gfx::select_driver(config.config.gpu.device);
    loop.watch(sfd, EPOLLIN, [&](uint32_t) {
#ifdef __APPLE__
        int sig;
        static_cast<void>(read(sfd, &sig, sizeof sig));
#else
        signalfd_siginfo info;
        read(sfd, &info, sizeof info);
#endif
        loop.quit();
    });
    bool purge = false;
    {
        lyren::App app(loop, bus, std::move(config), std::move(script), std::move(initial_uris));
        loop.run();
        purge = app.purge_requested();
    }
    if (purge && !purge_all_data(bus)) {
        lyren::log::warn("some user data directories could not be removed");
    }
    return 0;
}
