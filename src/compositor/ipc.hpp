#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

struct wl_display;
struct wl_event_source;

namespace gcwm {

using CommandHandler = std::function<std::string(std::string_view)>;

class IpcServer {
public:
    IpcServer() = default;
    ~IpcServer();

    bool start(wl_display& display, CommandHandler handler);
    void stop();

private:
    static int handle_event(int fd, std::uint32_t mask, void* data);

    int fd_ = -1;
    wl_event_source* event_source_ = nullptr;
    std::filesystem::path socket_path_;
    CommandHandler handler_;
};

std::filesystem::path default_ipc_socket_path();
std::string send_ipc_command(std::string_view command,
    const std::filesystem::path& socket_path);

} // namespace gcwm
