#include "browser/protocol.hpp"

#include <cerrno>
#include <cstdint>
#include <iostream>
#include <poll.h>
#include <string>
#include <string_view>
#include <sys/time.h>
#include <unistd.h>

namespace {

int connect_socket()
{
    sockaddr_un addr { };
    if (!browser_ipc::socket_address(addr)) {
        std::cerr << "Invalid or missing XDG_RUNTIME_DIR\n";
        return -1;
    }

    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }

    const timeval timeout { 5, 0 };
    if (::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0
        || ::connect(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
        ::close(fd);
        return -1;
    }

    return fd;
}

bool send_all(int fd, const void* data, std::size_t size)
{
    auto* bytes = static_cast<const char*>(data);

    while (size > 0) {
        const auto n = send(fd, bytes, size, MSG_NOSIGNAL);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0)
            return false;

        bytes += n;
        size -= static_cast<std::size_t>(n);
    }

    return true;
}

bool send_ready()
{
    constexpr std::string_view response = R"({"status":"ready"})";
    const auto length = static_cast<std::uint32_t>(response.size());
    std::cout.write(reinterpret_cast<const char*>(&length), sizeof(length));
    std::cout.write(response.data(), response.size());
    std::cout.flush();
    return static_cast<bool>(std::cout);
}

int forward_messages(int fd)
{
    pollfd fds[] { { STDIN_FILENO, POLLIN, 0 }, { fd, POLLIN | POLLRDHUP, 0 } };
    std::uint32_t length = 0;
    std::string payload;
    std::size_t offset = 0;
    while (true) {
        if (::poll(fds, 2, -1) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 1;
        }
        // Detect PADT's exit even with no browser events or a partial frame.
        if (fds[1].revents) {
            return 0;
        }
        const bool reading_header = payload.empty();
        auto* data = reading_header ? reinterpret_cast<char*>(&length) : payload.data();
        const auto size = reading_header ? sizeof(length) : payload.size();
        const auto count = ::read(STDIN_FILENO, data + offset, size - offset);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count == 0) {
            return reading_header && offset == 0 ? 0 : 1;
        }
        if (count < 0) {
            return 1;
        }
        offset += static_cast<std::size_t>(count);
        if (offset != size) {
            continue;
        }
        offset = 0;
        if (reading_header) {
            if (length == 0 || length > browser_ipc::max_message_size) {
                return 1;
            }
            payload.resize(length);
        } else if (send_all(fd, &length, sizeof(length)) && send_all(fd, payload.data(), payload.size())) {
            payload.clear();
        } else {
            return 1;
        }
    }
}

}

int main()
{
    const int fd = connect_socket();
    if (fd < 0) {
        return 1;
    }
    const int result = send_ready() ? forward_messages(fd) : 1;
    ::close(fd);
    return result;
}
