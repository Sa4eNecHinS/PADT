#include "wm/activity.hpp"
#include "wm/hyprland/hyprland.hpp"

std::optional<ActivityUpdate> parse_activity(WMKind kind, std::string_view event)
{
    switch (kind) {
    case WMKind::hyprland:
        return parse_hyprland_activity(event);
    case WMKind::niri:
    case WMKind::unknown:
        return std::nullopt;
    }
    return std::nullopt;
}
