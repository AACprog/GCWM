#include "config.hpp"
#include "ipc.hpp"
#include "server.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iostream>
#include <string>
#include <utility>

#include <getopt.h>
extern "C" {
#include <wlr/util/log.h>
}

namespace {

void print_usage(const char* program) {
    std::cout
        << "Usage:\n"
        << "  " << program << " [-n] [-c CONFIG] [-s STARTUP_COMMAND] [-t TERMINAL]\n"
        << "  " << program << " --msg COMMAND [--socket PATH]\n"
        << "  " << program << " --help | --version\n\n"
        << "Options:\n"
        << "  -c, --config PATH      Load configuration from PATH\n"
        << "  -s, --startup COMMAND  Run a shell command after startup\n"
        << "  -t, --terminal COMMAND Override the configured terminal\n"
        << "  -n, --nested          Run in a window inside the host Wayland/X11 session\n"
        << "      --msg COMMAND      Send a command to a running compositor\n"
        << "      --socket PATH      Use an explicit IPC socket path\n"
        << "  -h, --help             Show this help\n"
        << "      --version          Show the version\n";
}

}

int main(int argc, char** argv) {
    std::string startup_command;
    std::string terminal = "foot";
    std::string message;
    std::string socket_path;
    std::string config_path;
    bool terminal_selected = false;
    bool nested = false;

    const option options[] = {
        {"config", required_argument, nullptr, 'c'},
        {"startup", required_argument, nullptr, 's'},
        {"terminal", required_argument, nullptr, 't'},
        {"nested", no_argument, nullptr, 'n'},
        {"msg", required_argument, nullptr, 1000},
        {"socket", required_argument, nullptr, 1001},
        {"help", no_argument, nullptr, 'h'},
        {"version", no_argument, nullptr, 1002},
        {nullptr, 0, nullptr, 0},
    };

    int selected = 0;
    while ((selected = ::getopt_long(argc, argv, "c:s:t:nh", options, nullptr)) != -1) {
        switch (selected) {
        case 'c':
            config_path = optarg;
            break;
        case 's':
            startup_command = optarg;
            break;
        case 't':
            terminal = optarg;
            terminal_selected = true;
            break;
        case 'n':
            nested = true;
            break;
        case 1000:
            message = optarg;
            break;
        case 1001:
            socket_path = optarg;
            break;
        case 'h':
            print_usage(argv[0]);
            return 0;
        case 1002:
            std::cout << "gcwm 0.0.1\n";
            return 0;
        default:
            print_usage(argv[0]);
            return 2;
        }
    }

    if (optind != argc || (!message.empty() &&
            (!config_path.empty() || !startup_command.empty() || terminal_selected || nested))) {
        std::cerr << "Invalid combination of arguments\n";
        print_usage(argv[0]);
        return 2;
    }

    try {
        if (!message.empty()) {
            const std::filesystem::path path = socket_path.empty() ?
                gcwm::default_ipc_socket_path() : std::filesystem::path(socket_path);
            const std::string response = gcwm::send_ipc_command(message, path);
            std::cout << response;
            return response.starts_with("error ") ? 1 : 0;
        }
        if (nested) {
            const char* wayland_display = std::getenv("WAYLAND_DISPLAY");
            const char* x11_display = std::getenv("DISPLAY");
            const char* backend = wayland_display != nullptr && wayland_display[0] != '\0' ?
                "wayland" : x11_display != nullptr && x11_display[0] != '\0' ? "x11" : nullptr;
            if (backend == nullptr) {
                std::cerr << "Nested mode requires a host WAYLAND_DISPLAY or DISPLAY\n";
                return 1;
            }
            if (::setenv("WLR_BACKENDS", backend, 1) != 0) {
                std::cerr << "Cannot select nested backend: " << std::strerror(errno) << '\n';
                return 1;
            }
        }
        if (!socket_path.empty() && ::setenv("GCWM_SOCKET", socket_path.c_str(), 1) != 0) {
            std::cerr << "Cannot set GCWM_SOCKET: " << std::strerror(errno) << '\n';
            return 1;
        }

        gcwm::Config config;
        if (!config_path.empty()) {
            config = gcwm::load_config(config_path);
        } else {
            const std::filesystem::path default_path = gcwm::default_config_path();
            if (std::filesystem::exists(default_path)) {
                config = gcwm::load_config(default_path);
            }
        }

        wlr_log_init(WLR_INFO, nullptr);
        gcwm::Server server;
        server.set_config(std::move(config));
        if (terminal_selected) {
            server.set_terminal(terminal);
        }
        if (!server.initialize() || !server.start(startup_command)) {
            return 1;
        }
        server.run();
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "gcwm: " << error.what() << '\n';
        return 1;
    }
}
