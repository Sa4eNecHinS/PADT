#include "wm/hyprland/hyprland.hpp"

#include <iostream>
#include <nlohmann/json.hpp>

std::optional<DesktopState> query_hyprland_desktop_state()
{
    const auto response = request_hyprland_json("activewindow");
    if (!response) {
        return std::nullopt;
    }
    std::cout << "active window -> " << *response << '\n';

    try {
        const auto json = nlohmann::json::parse(*response);
        DesktopState state { };
        state.wm = WMKind::hyprland;
        if (json.is_object() && json.empty()) {
            return state;
        }

        state.address = json.at("address").get<std::string>();
        state.app = json.at("class").get<std::string>();
        state.title = json.at("title").get<std::string>();
        state.pid = json.at("pid").get<pid_t>();

        return state;

    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}
