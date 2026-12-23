#include "hyprland/desktop_state.hpp"

#include <nlohmann/json.hpp>
#include <string>

std::optional<DesktopState> parse_desktop_state(const std::string& response)
{
    try {
        const auto json = nlohmann::json::parse(response);
        if (json.is_object() && json.empty()) {
            return DesktopState { };
        }

        DesktopState state { };

        state.address = json.at("address").get<std::string>();
        state.app = json.at("class").get<std::string>();
        state.title = json.at("title").get<std::string>();
        state.pid = json.at("pid").get<pid_t>();

        return state;

    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}
