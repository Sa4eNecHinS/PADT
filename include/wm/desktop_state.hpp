#pragma once

#include <optional>
#include <string>
#include <sys/types.h>

enum class WMKind {
    unknown,
    hyprland,
    niri,
};

struct DesktopState {
    WMKind wm = WMKind::unknown;
    std::optional<std::string> app;
    std::optional<std::string> title;
    std::optional<std::string> address;
    std::optional<pid_t> pid;
};
