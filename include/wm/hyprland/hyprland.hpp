#pragma once

#include "activity/activity.hpp"
#include "wm/desktop_state.hpp"

#include <optional>
#include <string>
#include <string_view>

int connect_hyprland_events();
std::optional<std::string> request_hyprland_json(const std::string& command);
std::optional<DesktopState> query_hyprland_desktop_state();
std::optional<ActivityUpdate> parse_hyprland_activity(std::string_view event);
