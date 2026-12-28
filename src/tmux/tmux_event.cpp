#include "tmux/tmux_event.hpp"

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

constexpr std::size_t max_line = 32;

// SIGKILL leaves the filesystem socket behind. Only reclaim our own stale
// socket, not a live listener, a symlink, or an unrelated file at the path.
bool remove_stale_socket(const sockaddr_un& addr)
{
    struct stat before {}, after {};
    if (::lstat(addr.sun_path, &before) != 0 || !S_ISSOCK(before.st_mode)
        || before.st_uid != ::getuid()) {
        return false;
    }
    const int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (probe == -1) {
        return false;
    }
    const bool refused = ::connect(probe, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == -1
        && errno == ECONNREFUSED;
    ::close(probe);
    return refused && ::lstat(addr.sun_path, &after) == 0
        && before.st_dev == after.st_dev && before.st_ino == after.st_ino
        && ::unlink(addr.sun_path) == 0;
}

std::optional<TmuxEvent> parse_notification(std::string_view line)
{
    if (line == "tmux-changed") {
        return TmuxEvent { TmuxEvent::Kind::changed, {} };
    }
    if (line == "tmux-focus") {
        return TmuxEvent { TmuxEvent::Kind::focus, {} };
    }
    const auto separator = line.find(' ');
    if (separator == std::string_view::npos || line.size() > max_line) {
        return std::nullopt;
    }
    const auto pane = line.substr(separator + 1);
    if (pane.size() < 2 || pane.front() != '%'
        || pane.find_first_not_of("0123456789", 1) != std::string_view::npos) {
        return std::nullopt;
    }
    const auto name = line.substr(0, separator);
    if (name == "preexec") {
        return TmuxEvent { TmuxEvent::Kind::preexec, std::string(pane) };
    }
    if (name == "precmd") {
        return TmuxEvent { TmuxEvent::Kind::precmd, std::string(pane) };
    }
    if (name == "chpwd") {
        return TmuxEvent { TmuxEvent::Kind::chpwd, std::string(pane) };
    }
    return std::nullopt;
}

}

TmuxEventReader::TmuxEventReader(std::string socket_path)
    : socket_path_(std::move(socket_path))
{
    sockaddr_un addr { };

    if (socket_path_.empty() || socket_path_.size() >= sizeof(addr.sun_path)) {
        throw std::invalid_argument("Invalid tmux socket path");
    }

    // create unix socket
    int fd = ::socket(
        AF_UNIX,
        SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC,
        0);

    if (fd == -1) {
        throw std::system_error(
            errno, std::generic_category(), "tmux socket");
    }

    // free up resources
    auto fail = [&](const char* operation, bool bound) {
        int error = errno;
        ::close(fd);

        if (bound) {
            ::unlink(socket_path_.c_str());
        }

        throw std::system_error(
            error, std::generic_category(), operation);
    };

    addr.sun_family = AF_UNIX;
    std::memcpy(
        addr.sun_path,
        socket_path_.c_str(),
        socket_path_.size() + 1);

    const auto bind_socket = [&] { return ::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)); };
    if (bind_socket() == -1 && (errno != EADDRINUSE || !remove_stale_socket(addr) || bind_socket() == -1)) {
        fail("tmux bind", false);
    }

    // allow connecnt only an owner
    if (::chmod(socket_path_.c_str(), 0600) == -1) {
        fail("tmux chmod", true);
    }

    if (::listen(fd, 16) == -1) {
        fail("tmux listen", true);
    }

    listen_fd_ = fd;
}

TmuxEventReader::~TmuxEventReader()
{
    for (const auto& client : clients_) {
        ::close(client.first);
    }
    if (listen_fd_ != -1) {
        ::close(listen_fd_);
        ::unlink(socket_path_.c_str());
    }
}

void TmuxEventReader::accept_available()
{
    while (true) {
        int client = ::accept4(listen_fd_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (client >= 0) {
            clients_.try_emplace(client);
            continue;
        }
        if (errno == EINTR || errno == ECONNABORTED)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return;
        throw std::system_error(errno, std::generic_category(), "tmux accept");
    }
}

void TmuxEventReader::append_client_fds(std::vector<pollfd>& fds) const
{
    for (const auto& client : clients_)
        fds.push_back({ client.first, POLLIN, 0 });
}

std::vector<TmuxEvent> TmuxEventReader::read_client(const pollfd& client)
{
    auto& line = clients_.at(client.fd);
    std::vector<TmuxEvent> notifications;
    char buffer[4096];
    ssize_t size;
    do {
        size = ::recv(client.fd, buffer, sizeof(buffer), 0);
    } while (size < 0 && errno == EINTR);

    if (size > 0) {
        for (char c : std::string_view(buffer, static_cast<std::size_t>(size))) {
            if (c == '\n') {
                if (auto event = parse_notification(line)) {
                    notifications.push_back(std::move(*event));
                }
                line.clear();
            } else if (line.size() <= max_line) {
                // one extra byte marks an oversized line until the next newline.
                line.push_back(c);
            }
        }
        return notifications;
    }
    if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)
        && !(client.revents & (POLLERR | POLLHUP | POLLNVAL)))
        return {};

    ::close(client.fd);
    clients_.erase(client.fd);
    return {};
}
