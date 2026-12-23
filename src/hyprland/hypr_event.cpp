#include "hyprland/hypr_event.hpp"

#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <string>
#include <sys/socket.h>
#include <system_error>

HyprEventReader::HyprEventReader(int socket_fd)
    : socket_fd(socket_fd)
{
}

HyprReadResult HyprEventReader::read_available()
{
    HyprReadResult result;
    char buffer[4096];

    while (true) {
        ssize_t n = ::recv(
            socket_fd, buffer, sizeof(buffer), MSG_DONTWAIT);

        if (n > 0) {
            pending.append(buffer, static_cast<std::size_t>(n));
            continue;
        }

        if (n == 0) {
            result.disconnected = true;
            break;
        }

        // EINTR - interrupted function call
        if (errno == EINTR) {
            continue;
        }

        // EAGAIN - resourse temporarily unavailable
        // EWOULDBLOCK - operation would block
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }

        throw std::system_error(
            errno, std::generic_category(), "Hyprland recv");
    }

    while (true) {
        std::size_t newline = pending.find('\n');

        if (newline == std::string::npos) {
            break;
        }

        std::string line = pending.substr(0, newline);
        pending.erase(0, newline + 1);

        std::size_t separator = line.find(">>");

        if (separator == std::string::npos) {
            result.events.push_back({ line, "" });
        } else {
            result.events.push_back({ line.substr(0, separator),
                line.substr(separator + 2) });
        }
    }

    return result;
}
