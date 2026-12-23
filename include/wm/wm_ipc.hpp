#pragma once

#include "activity/activity.hpp"
#include "wm/desktop_state.hpp"

#include <optional>
#include <string>
#include <vector>

struct WMReadResult {
    std::vector<ActivityUpdate> updates;
    bool disconnected = false;
    bool active_title_invalidated = false;
};

class WMIPC {
private:
    WMKind kind_;
    int socket_fd_;
    std::string pending_;
    std::optional<DesktopState> desktop_state_;

    explicit WMIPC(WMKind kind);

public:
    WMIPC();
    ~WMIPC();

    WMIPC(const WMIPC&) = delete;
    WMIPC& operator=(const WMIPC&) = delete;

    int fd() const noexcept { return socket_fd_; }
    const std::optional<DesktopState>& desktop_state() const noexcept { return desktop_state_; }
    void refresh_desktop_state();
    WMReadResult read_available();
};
