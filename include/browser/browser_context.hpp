#pragma once

#include "activity/activity.hpp"
#include "wm/desktop_state.hpp"

#include <functional>
#include <map>
#include <poll.h>
#include <span>
#include <string_view>
#include <vector>

struct BrowserContext {
    BrowserTab tab;
    std::optional<std::string> url;
    std::optional<std::string> title;
};

struct BrowserObservation {
    std::optional<BrowserContext> context;
    BrowserContextStatus status = BrowserContextStatus::Observed;
};

class BrowserContextReader {
public:
    BrowserContextReader();
    ~BrowserContextReader();
    BrowserContextReader(const BrowserContextReader&) = delete;
    BrowserContextReader& operator=(const BrowserContextReader&) = delete;

    void append_fds(std::vector<pollfd>& fds) const;
    void process(std::span<const pollfd> fds, const std::function<void()>& changed);
    BrowserObservation observe(const DesktopState& desktop);
    void window_closed(std::string_view desktop_window);

private:
    struct Tab {
        std::uint64_t id;
        std::optional<std::string> url;
        std::optional<std::string> title;
    };
    struct Window {
        std::optional<Tab> tab;
        bool tab_pending = true;
        std::optional<std::string> desktop_window;
        bool desktop_closed = false;
        std::uint64_t tab_namespace = 0;
    };
    struct Client {
        std::uint64_t id;
        pid_t browser_pid;
        std::string pending;
        bool initialized = false;
        std::optional<std::uint64_t> focused_window;
        std::map<std::uint64_t, Window> windows;
        std::optional<std::string> stream;
        bool closing = false;
    };
    struct LostPairing {
        pid_t pid;
        std::uint64_t window;
        std::optional<std::string> stream;
        std::uint64_t tab_namespace;
        std::uint64_t last_connection;
        bool removed;
    };

    int listener_ = -1;
    std::string path_;
    std::uint64_t next_client_ = 0;
    std::map<int, Client> clients_;
    std::map<std::string, LostPairing, std::less<>> lost_pairings_;

    void accept_available();
    bool read_client(const pollfd& pfd, Client& client, const std::function<void()>& changed);
    bool apply(Client& client, std::string_view message);
    void lose_pairing(const Client& client, std::uint64_t id, const Window& window, bool removed);
    void restore_pairings();
    bool owned_alias(const Client& client, std::uint64_t id) const;
    void retire_aliases(pid_t pid, const std::optional<std::string>& stream, std::uint64_t id);
};
