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
    ucred peer { };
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

bool matches_title(std::string_view desktop,
    std::string_view tab)
{
    if (tab.empty())
        return false;

    if (desktop == tab)
        return true;

    const auto pos = desktop.rfind(" - ");

    return pos != std::string_view::npos
        && pos + 3 < desktop.size()
        && desktop.substr(0, pos) == tab;
}
}

BrowserContextReader::BrowserContextReader()
{
    sockaddr_un addr { };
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
            clients_.emplace(fd, Client { ++next_client_, pid, { }, false, { }, { }, { } });
        } else {
            ::close(fd);
        }
    }
}

bool BrowserContextReader::apply(Client& client, std::string_view message)
{
    const auto value = json::parse(message, nullptr, false);
    const auto update_window = [](Window& window, const json& entry, bool update_only = false) {
        const auto tab = optional_id(entry.at("tab_id"));
        auto url = text(entry.at("url"));
        // Browsers can send either null or an empty string before a URL is known.
        if (url && url->empty()) {
            url.reset();
        }
        auto title = text(entry.at("title"));
        // A metadata update cannot replace a known selection, even if the
        // browser considered that tab active when it queued the update.
        if (update_only && (!tab || (window.tab && window.tab->id != *tab))) {
            return;
        }
        window.tab_pending = !tab;
        if (!tab) {
            return; // Structural snapshots can see a window between active tabs.
        }
        if (!window.tab || window.tab->id != *tab || (url && window.tab->url != url)) {
            window.tab = Tab { *tab, std::move(url), std::move(title) };
        } else if (title) {
            window.tab->title = std::move(title);
        }
        // Missing metadata is not evidence that a known URL changed. Only
        // keep it for the same tab, not for a new selection or navigation.
    };
    try {
        const auto& type = value.at("type");
        // A snapshot replaces this connection's inventory atomically; focus
        // and tab messages are deltas and cannot initialize a connection.
        if (type == "snapshot") {
            const auto stream = value.contains("stream_id") ? text(value.at("stream_id")) : std::nullopt;
            if ((stream && (stream->empty() || stream->size() > 64))
                || (client.initialized && client.stream != stream)) {
                return false;
            }
            const auto focused = optional_id(value.at("focused_window_id"));
            const auto& entries = value.at("windows").get_ref<const json::array_t&>();
            if (entries.size() > max_windows) {
                return false;
            }
            std::map<std::uint64_t, Window> windows;
            for (const auto& entry : entries) {
                const auto key = id(entry.at("window_id"));
                Window window;
                if (const auto prev = client.windows.find(key); prev != client.windows.end()) {
                    window = prev->second;
                }
                update_window(window, entry);
                if (!windows.emplace(key, std::move(window)).second) {
                    return false;
                }
            }
            for (const auto& [key, window] : client.windows) {
                if (!windows.contains(key)) {
                    lose_pairing(client, key, window, true);
                }
            }
            client.windows = std::move(windows);
            client.focused_window = focused;
            client.stream = stream;
            client.initialized = true;
        } else if (client.initialized && type == "focus") {
            client.focused_window = optional_id(value.at("window_id"));
        } else if (client.initialized && type == "tab") {
            const auto key = id(value.at("window_id"));
            const bool update_only = value.value("update_only", false);
            const auto prev = client.windows.find(key);
            Window ignored;
            update_window(prev == client.windows.end() ? ignored : prev->second, value, update_only);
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
        restore_pairings();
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
    std::vector<int> closed;
    for (const auto& pfd : fds.subspan(1)) {
        auto& client = clients_.at(pfd.fd);
        if (pfd.revents && !read_client(pfd, client, changed)) {
            client.closing = true;
            closed.push_back(pfd.fd);
        }
    }
    // Reconcile EOFs with snapshots that are already readable in this wakeup
    // before publishing loss. File descriptor order is not event order.
    for (const auto fd : closed) {
        const auto& client = clients_.at(fd);
        for (const auto& [id, window] : client.windows) {
            lose_pairing(client, id, window, false);
        }
        ::close(fd);
        clients_.erase(fd);
    }
    if (!closed.empty()) {
        restore_pairings();
        changed();
    }
}

BrowserObservation BrowserContextReader::observe(const DesktopState& desktop)
{
    if (!desktop.window_id || !desktop.pid) {
        return { };
    }
    const auto observation = [](std::uint64_t id, const Window& window) -> BrowserObservation {
        if (window.tab_pending) {
            return { std::nullopt, BrowserContextStatus::Pending };
        }
        const auto& tab = *window.tab;
        return { BrowserContext { { window.tab_namespace, id, tab.id }, tab.url, tab.title } };
    };
    struct Candidate {
        const Client& client;
        std::uint64_t id;
        Window& window;
    };
    std::optional<Candidate> match;
    bool ambiguous = false;
    for (auto& [fd, client] : clients_) {
        if (client.browser_pid != desktop.pid) {
            continue;
        }
        ambiguous |= !client.initialized;
        for (auto& [id, window] : client.windows) {
            if (window.desktop_window == desktop.window_id) {
                // The compositor already selected this window. Browser focus
                // and competing profiles are irrelevant after pairing.
                return client.closing ? BrowserObservation { std::nullopt, BrowserContextStatus::Pending }
                                      : observation(id, window);
            }
            if (client.closing || window.desktop_window || window.desktop_closed || owned_alias(client, id)) {
                continue;
            }
            if (window.tab_pending || !window.tab->title || window.tab->title->empty()) {
                ambiguous = true;
            } else if (desktop.title && matches_title(*desktop.title, *window.tab->title)) {
                ambiguous |= match.has_value();
                match.emplace(client, id, window);
            }
        }
    }
    // Both streams supply evidence for a new one-to-one pairing. Count all
    // unpaired windows for this PID, even those not reporting browser focus.
    // A competing live profile must not take over a window just because its
    // owner disconnected while their titles happened to match. Legacy streams
    // can only re-pair through a new connection and the usual evidence.
    const auto lost = lost_pairings_.find(*desktop.window_id);
    const bool may_learn = lost == lost_pairings_.end() || lost->second.pid != desktop.pid
        || (!lost->second.stream && !lost->second.removed && match && match->client.id > lost->second.last_connection);
    if (match && !ambiguous && may_learn && match->client.focused_window == match->id) {
        match->window.desktop_window = desktop.window_id;
        match->window.tab_namespace = match->client.id;
        lost_pairings_.erase(*desktop.window_id);
        return observation(match->id, match->window);
    }
    return { };
}

void BrowserContextReader::window_closed(std::string_view desktop_window)
{
    if (const auto lost = lost_pairings_.find(desktop_window); lost != lost_pairings_.end()) {
        retire_aliases(lost->second.pid, lost->second.stream, lost->second.window);
        lost_pairings_.erase(lost);
    }
    for (auto& [fd, client] : clients_) {
        for (auto& [id, window] : client.windows) {
            if (window.desktop_window == desktop_window) {
                window.desktop_window.reset();
                // A compositor ID may be reused before the browser reports
                // removal of the old window. Don't let it be paired again.
                window.desktop_closed = true;
                retire_aliases(client.browser_pid, client.stream, id);
            }
        }
    }
}

void BrowserContextReader::lose_pairing(const Client& client, std::uint64_t id, const Window& window, bool removed)
{
    if (window.desktop_window) {
        lost_pairings_.insert_or_assign(*window.desktop_window,
            LostPairing { client.browser_pid, id, client.stream, window.tab_namespace, next_client_, removed });
        if (removed) {
            retire_aliases(client.browser_pid, client.stream, id);
        }
    }
}

void BrowserContextReader::restore_pairings()
{
    for (auto lost = lost_pairings_.begin(); lost != lost_pairings_.end();) {
        const auto& pairing = lost->second;
        Window* match = nullptr;
        if (pairing.stream && !pairing.removed) {
            for (auto& [fd, client] : clients_) {
                if (client.closing || client.browser_pid != pairing.pid || client.stream != pairing.stream) {
                    continue;
                }
                const auto window = client.windows.find(pairing.window);
                if (window != client.windows.end() && !window->second.desktop_window && !window->second.desktop_closed) {
                    if (match) {
                        match = nullptr;
                        break;
                    }
                    match = &window->second;
                }
            }
        }
        if (match && !match->tab_pending) {
            match->desktop_window = lost->first;
            match->tab_namespace = pairing.tab_namespace;
            lost = lost_pairings_.erase(lost);
        } else {
            ++lost;
        }
    }
}

bool BrowserContextReader::owned_alias(const Client& client, std::uint64_t id) const
{
    if (!client.stream) {
        return false;
    }
    for (const auto& [fd, other] : clients_) {
        if (other.id != client.id && other.browser_pid == client.browser_pid && other.stream == client.stream) {
            const auto alias = other.windows.find(id);
            if (alias != other.windows.end() && (alias->second.desktop_window || alias->second.desktop_closed)) {
                return true;
            }
        }
    }
    for (const auto& [desktop, lost] : lost_pairings_) {
        if (lost.pid == client.browser_pid && lost.stream == client.stream && lost.window == id) {
            return true;
        }
    }
    return false;
}

void BrowserContextReader::retire_aliases(pid_t pid, const std::optional<std::string>& stream, std::uint64_t id)
{
    if (!stream) {
        return;
    }
    for (auto& [fd, client] : clients_) {
        if (client.browser_pid == pid && client.stream == stream) {
            if (const auto alias = client.windows.find(id); alias != client.windows.end()) {
                alias->second.desktop_closed = true;
            }
        }
    }
}
