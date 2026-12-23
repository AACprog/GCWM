#include "ipc.hpp"

#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <system_error>

#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#include <wayland-server-core.h>
extern "C" {
#include <wlr/util/log.h>
}

namespace gcwm {

IpcServer::~IpcServer() {
    stop();
}

bool IpcServer::start(wl_display& display, CommandHandler handler) {
    if (fd_ >= 0) {
        return true;
    }
    if (!handler) {
        return false;
    }

    try {
        socket_path_ = default_ipc_socket_path();
    } catch (const std::exception& error) {
        wlr_log(WLR_ERROR, "%s", error.what());
        return false;
    }

    const std::string path = socket_path_.string();
    if (path.size() >= sizeof(sockaddr_un::sun_path)) {
        wlr_log(WLR_ERROR, "IPC socket path is too long: %s", path.c_str());
        socket_path_.clear();
        return false;
    }

    struct stat status = {};
    if (::lstat(path.c_str(), &status) == 0) {
        if (!S_ISSOCK(status.st_mode) || ::unlink(path.c_str()) != 0) {
            wlr_log(WLR_ERROR, "Refusing to replace non-socket IPC path: %s",
                path.c_str());
            socket_path_.clear();
            return false;
        }
    } else if (errno != ENOENT) {
        wlr_log(WLR_ERROR, "Cannot inspect IPC socket %s: %s", path.c_str(),
            std::strerror(errno));
        socket_path_.clear();
        return false;
    }

    fd_ = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd_ < 0) {
        wlr_log(WLR_ERROR, "Cannot create IPC socket: %s", std::strerror(errno));
        socket_path_.clear();
        return false;
    }

    sockaddr_un address = {};
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    if (::bind(fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
        ::chmod(path.c_str(), S_IRUSR | S_IWUSR) != 0) {
        wlr_log(WLR_ERROR, "Cannot bind IPC socket %s: %s", path.c_str(),
            std::strerror(errno));
        stop();
        return false;
    }

    handler_ = std::move(handler);
    wl_event_loop* loop = wl_display_get_event_loop(&display);
    event_source_ = wl_event_loop_add_fd(loop, fd_, WL_EVENT_READABLE,
        &IpcServer::handle_event, this);
    if (event_source_ == nullptr) {
        wlr_log(WLR_ERROR, "Cannot add IPC socket to the Wayland event loop");
        stop();
        return false;
    }

    wlr_log(WLR_INFO, "IPC available at %s", path.c_str());
    return true;
}

void IpcServer::stop() {
    if (event_source_ != nullptr) {
        wl_event_source_remove(event_source_);
        event_source_ = nullptr;
    }
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    if (!socket_path_.empty()) {
        ::unlink(socket_path_.c_str());
        socket_path_.clear();
    }
    handler_ = {};
}

int IpcServer::handle_event(int fd, std::uint32_t mask, void* data) {
    auto& self = *static_cast<IpcServer*>(data);
    if (!(mask & WL_EVENT_READABLE)) {
        return 0;
    }

    std::array<char, 4096> buffer = {};
    sockaddr_un peer = {};
    socklen_t peer_size = sizeof(peer);
    const ssize_t size = ::recvfrom(fd, buffer.data(), buffer.size(), 0,
        reinterpret_cast<sockaddr*>(&peer), &peer_size);
    if (size < 0) {
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            wlr_log(WLR_ERROR, "IPC receive failed: %s", std::strerror(errno));
        }
        return 0;
    }

    std::string response;
    try {
        response = self.handler_(std::string_view(buffer.data(),
            static_cast<std::size_t>(size)));
    } catch (const std::exception& error) {
        response = std::string("error ") + error.what();
    } catch (...) {
        response = "error unknown IPC handler failure";
    }
    if (response.empty() || response.back() != '\n') {
        response.push_back('\n');
    }

    if (peer_size > 0) {
        ::sendto(fd, response.data(), response.size(), MSG_NOSIGNAL,
            reinterpret_cast<const sockaddr*>(&peer), peer_size);
    }
    return 0;
}

std::filesystem::path default_ipc_socket_path() {
    if (const char* override = std::getenv("GCWM_SOCKET");
        override != nullptr && *override != '\0') {
        return override;
    }
    const char* runtime_directory = std::getenv("XDG_RUNTIME_DIR");
    const char* wayland_display = std::getenv("WAYLAND_DISPLAY");
    if (runtime_directory == nullptr || *runtime_directory == '\0') {
        throw std::runtime_error("XDG_RUNTIME_DIR is not set");
    }
    if (wayland_display == nullptr || *wayland_display == '\0') {
        throw std::runtime_error("WAYLAND_DISPLAY is not set");
    }
    return std::filesystem::path(runtime_directory) /
        (std::string("gcwm-") + wayland_display + ".sock");
}

std::string send_ipc_command(std::string_view command,
    const std::filesystem::path& socket_path) {
    if (command.empty()) {
        throw std::invalid_argument("IPC command cannot be empty");
    }
    const std::string path = socket_path.string();
    if (path.size() >= sizeof(sockaddr_un::sun_path)) {
        throw std::invalid_argument("IPC socket path is too long");
    }

    const int fd = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        throw std::system_error(errno, std::generic_category(),
            "Cannot create IPC client socket");
    }

    try {
        sockaddr_un local = {};
        local.sun_family = AF_UNIX;
        if (::bind(fd, reinterpret_cast<sockaddr*>(&local), sizeof(sa_family_t)) != 0) {
            throw std::system_error(errno, std::generic_category(),
                "Cannot autobind IPC client socket");
        }

        sockaddr_un remote = {};
        remote.sun_family = AF_UNIX;
        std::memcpy(remote.sun_path, path.c_str(), path.size() + 1);
        if (::sendto(fd, command.data(), command.size(), MSG_NOSIGNAL,
                reinterpret_cast<const sockaddr*>(&remote), sizeof(remote)) < 0) {
            throw std::system_error(errno, std::generic_category(),
                "Cannot send IPC command");
        }

        pollfd descriptor = {fd, POLLIN, 0};
        int ready;
        do {
            ready = ::poll(&descriptor, 1, 2000);
        } while (ready < 0 && errno == EINTR);
        if (ready < 0) {
            throw std::system_error(errno, std::generic_category(),
                "Cannot wait for IPC response");
        }
        if (ready == 0) {
            throw std::runtime_error("Timed out waiting for IPC response");
        }

        std::array<char, 16384> response = {};
        const ssize_t size = ::recv(fd, response.data(), response.size(), 0);
        if (size < 0) {
            throw std::system_error(errno, std::generic_category(),
                "Cannot receive IPC response");
        }
        ::close(fd);
        return std::string(response.data(), static_cast<std::size_t>(size));
    } catch (...) {
        ::close(fd);
        throw;
    }
}

} // namespace gcwm
