#include "wm/wm_ipc.hpp"
#include "wm/hyprland/hyprland.hpp"

#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <sys/socket.h>
#include <system_error>
#include <utility>

namespace {

WMKind detect_compositor()
{
    const char* hyprland = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    const char* niri = std::getenv("NIRI_SOCKET");
    if (hyprland && *hyprland) {
        return WMKind::hyprland;
    }
    if (niri && *niri) {
        return WMKind::niri;
    }
    return WMKind::unknown;
}

}

WMIPC::WMIPC()
    : WMIPC(detect_compositor())
{
    // Hyprland uses a separate request socket. Niri sends both initial
    // snapshots on the event stream and starts out unclassified.
    if (kind_ == WMKind::hyprland) {
        desktop_state_ = query_hyprland_desktop_state();
    }
}

WMIPC::WMIPC(WMKind kind)
    : kind_(kind)
    , socket_fd_(-1)
{
    switch (kind_) {
    case WMKind::hyprland:
        socket_fd_ = connect_hyprland_events();
        break;
    case WMKind::niri:
        niri_.emplace();
        socket_fd_ = connect_niri_events();
        break;
    case WMKind::unknown:
        throw std::runtime_error("Could not detect a supported Wayland compositor");
    }
    if (socket_fd_ == -1) {
        throw std::runtime_error("Could not connect to compositor event socket");
    }
}

WMIPC::~WMIPC()
{
    ::close(socket_fd_);
}

WMReadResult WMIPC::read_available(bool refresh_desktop)
{
    WMReadResult result;
    char buffer[4096];

    while (true) {
        ssize_t n = ::recv(
            socket_fd_, buffer, sizeof(buffer), MSG_DONTWAIT);

        if (n > 0) {
            pending_.append(buffer, static_cast<std::size_t>(n));
            continue;
        }

        if (n == 0) {
            result.disconnected = true;
            break;
        }

        if (errno == EINTR) {
            continue;
        }

        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            break;
        }

        throw std::system_error(
            errno, std::generic_category(), "compositor recv");
    }

    HyprlandEventBatch hyprland;
    std::vector<std::string> closed_windows;
    std::string_view remaining(pending_);
    while (!remaining.empty()) {
        const auto newline = remaining.find('\n');
        if (newline == std::string_view::npos) {
            break;
        }
        const auto line = remaining.substr(0, newline);
        if (niri_) {
            auto next = niri_->apply(line, &closed_windows);
            for (auto& id : closed_windows) {
                result.updates.emplace_back(DesktopWindowClosed { std::move(id) });
            }
            closed_windows.clear();
            if (next && next != desktop_state_) {
                // Workspace and window updates aren't atomic. Collapse only
                // adjacent unfocused snapshots, never distinct focus changes.
                if (!result.updates.empty()
                    && std::holds_alternative<std::optional<DesktopState>>(result.updates.back())
                    && desktop_state_ && !desktop_state_->window_id && !next->window_id) {
                    result.updates.pop_back();
                }
                desktop_state_ = std::move(next);
                result.updates.emplace_back(desktop_state_);
            }
        } else {
            hyprland.apply(line, desktop_state_);
        }
        remaining.remove_prefix(newline + 1);
    }
    pending_.erase(0, pending_.size() - remaining.size());

    for (auto& id : hyprland.closed_windows) {
        result.updates.emplace_back(DesktopWindowClosed { std::move(id) });
    }
    if (kind_ == WMKind::hyprland && !result.disconnected
        && (refresh_desktop || hyprland.desktop_invalidated || hyprland.title_invalidated)) {
        desktop_state_ = query_hyprland_desktop_state();
        result.updates.emplace_back(desktop_state_);
    }

    return result;
}
