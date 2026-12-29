#pragma once

#include "wm/desktop_state.hpp"
#include "wm/niri/niri.hpp"

#include <optional>
#include <string>
#include <vector>

struct WMReadResult {
    // Keep ordered changes: several focus boundaries may share a socket read.
    std::vector<std::optional<DesktopState>> desktops;
    bool disconnected = false;
};

class WMIPC {
private:
    WMKind kind_;
    int socket_fd_;
    std::string pending_;
    std::optional<DesktopState> desktop_state_;
    std::optional<NiriEventStream> niri_;

    explicit WMIPC(WMKind kind);

public:
    WMIPC();
    ~WMIPC();

    WMIPC(const WMIPC&) = delete;
    WMIPC& operator=(const WMIPC&) = delete;

    int fd() const noexcept { return socket_fd_; }
    const std::optional<DesktopState>& desktop_state() const noexcept { return desktop_state_; }
    WMReadResult read_available(bool refresh_desktop = false);
};
