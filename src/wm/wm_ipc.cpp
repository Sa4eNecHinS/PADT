#include "wm/wm_ipc.hpp"
#include "wm/activity.hpp"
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
    // Subscribe first so changes during the initial query stay queued.
    refresh_desktop_state();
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
        throw std::runtime_error("Niri IPC is not supported yet");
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

void WMIPC::refresh_desktop_state()
{
    switch (kind_) {
    case WMKind::hyprland:
        desktop_state_ = query_hyprland_desktop_state();
        break;
    case WMKind::niri:
    case WMKind::unknown:
        break;
    }
}

WMReadResult WMIPC::read_available()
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

    std::string_view remaining(pending_);
    while (!remaining.empty()) {
        const auto newline = remaining.find('\n');
        if (newline == std::string_view::npos) {
            break;
        }
        if (auto update = parse_activity(kind_, remaining.substr(0, newline))) {
            if (desktop_state_ && desktop_state_->address && update->window_address
                && *desktop_state_->address == *update->window_address) {
                if (update->kind == UpdateKind::window_title_changed) {
                    desktop_state_->title = update->title;
                    result.active_title_invalidated = false;
                } else if (update->kind == UpdateKind::window_title_invalidated) {
                    result.active_title_invalidated = true;
                }
            }
            result.updates.push_back(std::move(*update));
        }
        remaining.remove_prefix(newline + 1);
    }
    pending_.erase(0, pending_.size() - remaining.size());

    return result;
}
