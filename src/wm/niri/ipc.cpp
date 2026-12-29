#include "wm/niri/niri.hpp"

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <sys/socket.h>
#include <sys/un.h>
#include <system_error>
#include <unistd.h>

int connect_niri_events()
{
    const char* path = std::getenv("NIRI_SOCKET");
    sockaddr_un address {};
    if (!path || !*path || std::strlen(path) >= sizeof(address.sun_path)) {
        throw std::runtime_error("Invalid NIRI_SOCKET path");
    }
    address.sun_family = AF_UNIX;
    std::memcpy(address.sun_path, path, std::strlen(path) + 1);
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd == -1) {
        throw std::system_error(errno, std::generic_category(), "Niri socket");
    }
    if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == -1) {
        const int error = errno;
        ::close(fd);
        throw std::system_error(error, std::generic_category(), "connect NIRI_SOCKET");
    }

    // EventStream is a JSON unit variant, not an object. No further requests
    // are allowed on this connection. The reply shares the event line buffer.
    std::string_view request = "\"EventStream\"\n";
    while (!request.empty()) {
        const auto n = ::send(fd, request.data(), request.size(), MSG_NOSIGNAL);
        if (n == -1 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            const int error = n < 0 ? errno : EPIPE;
            ::close(fd);
            throw std::system_error(error, std::generic_category(), "Niri EventStream request");
        }
        request.remove_prefix(n);
    }
    ::shutdown(fd, SHUT_WR);
    return fd;
}
