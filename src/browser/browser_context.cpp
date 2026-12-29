#include "browser/browser_context.hpp"
#include "browser/protocol.hpp"
#include "ipc/unix_socket.hpp"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <iostream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <unistd.h>
#include <utility>

namespace {
using nlohmann::json;
constexpr auto socket_errors = POLLERR | POLLHUP | POLLNVAL;
constexpr std::size_t max_clients = 64;
constexpr std::size_t max_windows = 256;

pid_t browser_pid(int fd)
{
    ucred peer {};
    socklen_t size = sizeof(peer);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0
        || peer.uid != ::getuid() || peer.pid <= 0) {
        return 0;
    }
    // Chromium launches its native messaging executable as a child. Do not
    // accept a self-reported PID or match unrelated clients via a shared ancestor.
    std::ifstream status("/proc/" + std::to_string(peer.pid) + "/status");
    for (std::string line; std::getline(status, line);) {
        if (line.starts_with("PPid:")) {
            pid_t parent = 0;
            if (std::istringstream(line.substr(5)) >> parent && parent > 1) {
                return parent;
            }
            break;
        }
    }
    return 0;
}

std::uint64_t id(const json& value)
{
    if (!value.is_number_unsigned()) {
        throw std::invalid_argument("invalid browser id");
    }
    return value.get<std::uint64_t>();
}

std::optional<std::uint64_t> optional_id(const json& value)
{
    return value.is_null() ? std::nullopt : std::optional { id(value) };
}

std::optional<std::string> text(const json& value)
{
    return value.is_null() ? std::nullopt : std::optional { value.get<std::string>() };
}

bool matches_title(std::string_view desktop, std::string_view tab)
{
    if (tab.empty() || !desktop.starts_with(tab)) {
        return false;
    }
    const auto suffix = desktop.substr(tab.size());
    return suffix.empty() || suffix == " - Google Chrome" || suffix == " - Google Chrome for Testing"
        || suffix == " - Chromium"
        || suffix == " - Brave" || suffix == " - Brave Browser" || suffix == " - Microsoft Edge"
        || suffix == " - Vivaldi" || suffix == " - Opera";
}
}

BrowserContextReader::BrowserContextReader()
{
    sockaddr_un addr {};
    if (!browser_ipc::socket_address(addr)) {
        std::cerr << "[browser] disabled: invalid or missing XDG_RUNTIME_DIR\n";
        return;
    }
    path_ = addr.sun_path;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        std::cerr << "[browser] socket: " << std::strerror(errno) << '\n';
        return;
    }
    const auto bind_socket = [&] { return ::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)); };
    if (bind_socket() < 0 && (errno != EADDRINUSE || !remove_stale_socket(addr) || bind_socket() < 0)) {
        std::cerr << "[browser] could not bind " << path_ << '\n';
        ::close(fd);
        return;
    }
    if (::listen(fd, static_cast<int>(max_clients)) < 0) {
        std::cerr << "[browser] listen: " << std::strerror(errno) << '\n';
        ::close(fd);
        ::unlink(path_.c_str());
        return;
    }
    // PADT's private umask applies from bind onward.
    listener_ = fd;
}

BrowserContextReader::~BrowserContextReader()
{
    for (const auto& [fd, client] : clients_) {
        ::close(fd);
    }
    if (listener_ >= 0) {
        ::close(listener_);
        ::unlink(path_.c_str());
    }
}

void BrowserContextReader::append_fds(std::vector<pollfd>& fds) const
{
    fds.push_back({ listener_, POLLIN, 0 });
    for (const auto& [fd, client] : clients_) {
        fds.push_back({ fd, POLLIN, 0 });
    }
}

void BrowserContextReader::accept_available()
{
    // Bound the accepts per wakeup so compositor and tmux processing can run.
    for (std::size_t i = 0; i < max_clients; ++i) {
        const int fd = ::accept4(listener_, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) {
                continue;
            }
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                std::cerr << "[browser] accept: " << std::strerror(errno) << '\n';
            }
            return;
        }
        if (const auto pid = browser_pid(fd); pid > 0 && clients_.size() < max_clients) {
            clients_.emplace(fd, Client { ++next_client_, pid, {}, false, {}, {} });
        } else {
            ::close(fd);
        }
    }
}

bool BrowserContextReader::apply(Client& client, std::string_view message)
{
    const auto value = json::parse(message, nullptr, false);
    const auto read_window = [](const json& entry) {
        return Window { optional_id(entry.at("tab_id")), text(entry.at("url")), text(entry.at("title")), {} };
    };
    try {
        const auto& type = value.at("type");
        // A snapshot replaces this connection's inventory atomically; focus
        // and tab messages are deltas and cannot initialize a connection.
        if (type == "snapshot") {
            const auto focused = optional_id(value.at("focused_window_id"));
            const auto& entries = value.at("windows").get_ref<const json::array_t&>();
            if (entries.size() > max_windows) {
                return false;
            }
            std::map<std::uint64_t, Window> windows;
            for (const auto& entry : entries) {
                const auto key = id(entry.at("window_id"));
                auto window = read_window(entry);
                if (const auto prev = client.windows.find(key); prev != client.windows.end()) {
                    window.desktop_window = prev->second.desktop_window;
                }
                if (!windows.emplace(key, std::move(window)).second) {
                    return false;
                }
            }
            client.windows = std::move(windows);
            client.focused_window = focused;
            client.initialized = true;
        } else if (client.initialized && type == "focus") {
            client.focused_window = optional_id(value.at("window_id"));
        } else if (client.initialized && type == "tab") {
            const auto key = id(value.at("window_id"));
            auto window = read_window(value);
            if (const auto prev = client.windows.find(key); prev != client.windows.end()) {
                window.desktop_window = std::move(prev->second.desktop_window);
                prev->second = std::move(window);
            }
        } else {
            return false;
        }
    } catch (const json::exception&) {
        return false;
    } catch (const std::invalid_argument&) {
        return false;
    }
    return true;
}

bool BrowserContextReader::read_client(const pollfd& pfd, Client& client,
    const std::function<void()>& changed)
{
    char buffer[16384];
    ssize_t count;
    do {
        count = ::recv(pfd.fd, buffer, sizeof(buffer), 0);
    } while (count < 0 && errno == EINTR);
    if (count <= 0) {
        return count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && !(pfd.revents & socket_errors);
    }
    client.pending.append(buffer, static_cast<std::size_t>(count));
    std::string_view frames(client.pending);
    while (frames.size() >= sizeof(std::uint32_t)) {
        std::uint32_t length;
        std::memcpy(&length, frames.data(), sizeof(length));
        if (length == 0 || length > browser_ipc::max_message_size) {
            return false;
        }
        if (frames.size() - sizeof(length) < length) {
            break;
        }
        if (!apply(client, frames.substr(sizeof(length), length))) {
            return false;
        }
        changed(); // Do not collapse distinct tab changes from one socket read.
        frames.remove_prefix(sizeof(length) + length);
    }
    client.pending.erase(0, client.pending.size() - frames.size());
    return true;
}

void BrowserContextReader::process(std::span<const pollfd> fds, const std::function<void()>& changed)
{
    if (fds.front().revents & socket_errors) {
        std::cerr << "[browser] listening socket lost\n";
        ::close(std::exchange(listener_, -1));
        ::unlink(path_.c_str());
    } else if (fds.front().revents & POLLIN) {
        accept_available();
    }
    for (const auto& pfd : fds.subspan(1)) {
        if (pfd.revents && !read_client(pfd, clients_.at(pfd.fd), changed)) {
            ::close(pfd.fd);
            clients_.erase(pfd.fd);
            changed();
        }
    }
}

std::optional<BrowserContext> BrowserContextReader::context(const DesktopState& desktop)
{
    if (!desktop.window_id || !desktop.pid) {
        return std::nullopt;
    }
    // A native connection identifies a profile stream, not a desktop window.
    // Learn a one-to-one pairing only if its title identifies one window in
    // this process. Established pairings survive title changes and focus loss.
    bool desktop_is_bound = false;
    std::optional<BrowserContext> bound_context;
    std::optional<BrowserContext> unbound_context;
    Window* title_match = nullptr;
    bool may_learn = true;
    for (auto& [fd, client] : clients_) {
        if (client.browser_pid != desktop.pid) {
            continue;
        }
        for (auto& [id, window] : client.windows) {
            const auto focused_tab = [&]() -> std::optional<BrowserContext> {
                if (client.focused_window == id && window.tab) {
                    return BrowserContext { { client.id, id, *window.tab }, window.url };
                }
                return std::nullopt;
            };
            if (window.desktop_window == desktop.window_id) {
                desktop_is_bound = true;
                bound_context = focused_tab();
            } else if (!window.desktop_window) {
                if (!window.title || window.title->empty()) {
                    may_learn = false;
                } else if (desktop.title && matches_title(*desktop.title, *window.title)) {
                    may_learn &= title_match == nullptr;
                    title_match = &window;
                    if (auto tab = focused_tab()) {
                        unbound_context = std::move(tab);
                    }
                }
            }
        }
    }
    if (desktop_is_bound) {
        // Another profile with the same PID and title can report focus before
        // the previously focused profile reports blur. Don't guess in that gap.
        return unbound_context ? std::nullopt : std::move(bound_context);
    }
    if (unbound_context && may_learn) {
        title_match->desktop_window = desktop.window_id;
        return unbound_context;
    }
    return std::nullopt;
}
