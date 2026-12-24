#include "wm/hyprland/hyprland.hpp"

namespace {

// Socket events omit the prefix used by j/activewindow.
std::string window_address(std::string_view address)
{
    return address.starts_with("0x") ? std::string(address) : "0x" + std::string(address);
}

}

std::optional<ActivityUpdate> parse_hyprland_activity(std::string_view event)
{
    const auto delimiter = event.find(">>");
    const auto name = event.substr(0, delimiter);
    const auto data = delimiter == std::string_view::npos
        ? std::string_view {} : event.substr(delimiter + 2);

    // The active workspace or its window count can change without a focus event.
    if (name == "workspace" || name == "workspacev2" || name == "focusedmon"
        || name == "focusedmonv2" || name == "activespecial" || name == "activespecialv2"
        || name == "moveworkspace" || name == "moveworkspacev2" || name == "openwindow"
        || name == "closewindow" || name == "movewindow" || name == "movewindowv2") {
        ActivityUpdate update { };
        update.kind = UpdateKind::workspace_invalidated;
        return update;
    }

    if (name == "activewindow") {
        const std::size_t separator = data.find(',');

        if (separator == std::string_view::npos) {
            return std::nullopt;
        }

        ActivityUpdate update { };
        update.kind = UpdateKind::active_window_changed;
        update.app_name = data.substr(0, separator);
        update.title = data.substr(separator + 1);
        return update;
    }

    if (name == "activewindowv2") {
        ActivityUpdate update { };
        update.kind = UpdateKind::active_window_address_changed;
        update.window_address = data;
        return update;
    }

    if (name == "windowtitlev2") {
        const std::size_t separator = data.find(',');

        if (separator == std::string_view::npos || separator == 0) {
            return std::nullopt;
        }

        ActivityUpdate update { };
        update.kind = UpdateKind::window_title_changed;
        update.window_address = window_address(data.substr(0, separator));
        update.title = data.substr(separator + 1);
        return update;
    }

    if (name == "windowtitle") {
        if (data.empty()) {
            return std::nullopt;
        }

        ActivityUpdate update { };
        update.kind = UpdateKind::window_title_invalidated;
        update.window_address = window_address(data);
        return update;
    }

    return std::nullopt;
}
