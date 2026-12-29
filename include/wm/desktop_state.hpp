#pragma once

#include <optional>
#include <string>
#include <sys/types.h>

enum class WMKind {
    unknown,
    hyprland,
    niri,
};

enum class WorkspaceOccupancy { Unknown, Empty, Occupied };

struct DesktopState {
    WMKind wm = WMKind::unknown;
    WorkspaceOccupancy workspace = WorkspaceOccupancy::Unknown;
    std::optional<std::string> app;
    std::optional<std::string> title;
    // Opaque within the compositor session: never parse it outside the adapter.
    std::optional<std::string> window_id;
    std::optional<pid_t> pid;

    bool operator==(const DesktopState&) const = default;
};
