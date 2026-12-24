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
    std::optional<std::string> address;
    std::optional<pid_t> pid;
};
