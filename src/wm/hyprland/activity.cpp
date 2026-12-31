#include "wm/hyprland/hyprland.hpp"

#include <iomanip>
#include <iostream>

namespace {

// Socket events omit the prefix used by j/activewindow.
std::string window_id(std::string_view address)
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
    if (name == "closewindow" && !data.empty()) {
        ActivityUpdate update { };
        update.kind = UpdateKind::window_closed;
        update.window_id = window_id(data);
        return update;
    }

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
        update.kind = UpdateKind::active_window_id_changed;
        update.window_id = data.empty() ? "" : window_id(data);
        return update;
    }

    if (name == "windowtitlev2") {
        const std::size_t separator = data.find(',');

        if (separator == std::string_view::npos || separator == 0) {
            return std::nullopt;
        }

        ActivityUpdate update { };
        update.kind = UpdateKind::window_title_changed;
        update.window_id = window_id(data.substr(0, separator));
        update.title = data.substr(separator + 1);
        return update;
    }

    if (name == "windowtitle") {
        if (data.empty()) {
            return std::nullopt;
        }

        ActivityUpdate update { };
        update.kind = UpdateKind::window_title_invalidated;
        update.window_id = window_id(data);
        return update;
    }

    return std::nullopt;
}

void HyprlandEventBatch::apply(std::string_view line, std::optional<DesktopState>& desktop)
{
    const auto update = parse_hyprland_activity(line);
    if (!update) {
        return;
    }
    switch (update->kind) {
    case UpdateKind::active_window_changed:
        std::cout << "[desktop] focus app=" << std::quoted(update->app_name.value_or(""))
                  << " title=" << std::quoted(update->title.value_or("")) << '\n';
        [[fallthrough]];
    case UpdateKind::active_window_id_changed:
    case UpdateKind::workspace_invalidated:
        desktop_invalidated = true;
        break;
    case UpdateKind::window_closed:
        closed_windows.push_back(*update->window_id);
        desktop_invalidated = true;
        break;
    case UpdateKind::window_title_invalidated:
        if (desktop && desktop->window_id == update->window_id) {
            title_invalidated = true;
        }
        break;
    case UpdateKind::window_title_changed:
        std::cout << "[desktop] title window=" << update->window_id.value_or("")
                  << " title=" << std::quoted(update->title.value_or("")) << '\n';
        if (desktop && desktop->window_id == update->window_id) {
            desktop->title = update->title;
            // windowtitlev2 can resolve a preceding windowtitle in this batch.
            title_invalidated = false;
        }
        break;
    }
}
