#pragma once

#include <optional>
#include <string>

struct DesktopState {
    std::optional<std::string> app;
    std::optional<std::string> title;
    std::optional<std::string> address;
    std::optional<pid_t> pid;
};

std::optional<DesktopState> parse_desktop_state(const std::string& response);
