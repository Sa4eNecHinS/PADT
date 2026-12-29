#include "wm/hyprland/hyprland.hpp"

#include <nlohmann/json.hpp>

namespace {

WorkspaceOccupancy query_workspace()
{
    const auto response = request_hyprland_json("activeworkspace");
    if (response) {
        const auto workspace = nlohmann::json::parse(*response, nullptr, false);
        const auto count = workspace.find("windows");
        if (count != workspace.end() && count->is_number_integer() && *count >= 0) {
            return *count == 0 ? WorkspaceOccupancy::Empty : WorkspaceOccupancy::Occupied;
        }
    }
    return WorkspaceOccupancy::Unknown;
}

}

std::optional<DesktopState> query_hyprland_desktop_state()
{
    const auto response = request_hyprland_json("activewindow");
    if (!response) {
        return std::nullopt;
    }
    try {
        const auto json = nlohmann::json::parse(*response);
        DesktopState state { };
        state.wm = WMKind::hyprland;
        // A focused window proves occupancy. Loss of focus alone proves nothing.
        if (json.is_object() && (json.empty() || json.at("address") == "")) {
            state.workspace = query_workspace();
            return state;
        }

        state.workspace = WorkspaceOccupancy::Occupied;
        state.window_id = json.at("address").get<std::string>();
        state.app = json.at("class").get<std::string>();
        state.title = json.at("title").get<std::string>();
        state.pid = json.at("pid").get<pid_t>();

        return state;

    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}
