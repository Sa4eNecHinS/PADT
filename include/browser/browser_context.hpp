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
};

class BrowserContextReader {
public:
    BrowserContextReader();
    ~BrowserContextReader();
    BrowserContextReader(const BrowserContextReader&) = delete;
    BrowserContextReader& operator=(const BrowserContextReader&) = delete;

    void append_fds(std::vector<pollfd>& fds) const;
    void process(std::span<const pollfd> fds, const std::function<void()>& changed);
    std::optional<BrowserContext> context(const DesktopState& desktop);

private:
    struct Window {
        std::optional<std::uint64_t> tab;
        std::optional<std::string> url;
        std::optional<std::string> title;
        std::optional<std::string> desktop_window;
    };
    struct Client {
        std::uint64_t id;
        pid_t browser_pid;
        std::string pending;
        bool initialized = false;
        std::optional<std::uint64_t> focused_window;
        std::map<std::uint64_t, Window> windows;
    };

    int listener_ = -1;
    std::string path_;
    std::uint64_t next_client_ = 0;
    std::map<int, Client> clients_;

    void accept_available();
    bool read_client(const pollfd& pfd, Client& client, const std::function<void()>& changed);
    static bool apply(Client& client, std::string_view message);
};
