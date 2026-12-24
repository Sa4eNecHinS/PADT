#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <sys/types.h>

using Timestamp = std::chrono::system_clock::time_point;

struct ActivityContext {
    std::string window_address;
    std::optional<pid_t> pid;
    std::string app;
    std::optional<std::string> title;
    std::optional<std::string> sub_app;
    std::optional<std::string> cwd;
    std::optional<std::string> tmux_session;
    std::optional<std::string> tmux_pane;
};

struct Activity {
    ActivityContext context;
    Timestamp start_time;
    Timestamp end_time;
};

enum class UpdateKind {
    workspace_invalidated,
    active_window_changed,
    active_window_address_changed,
    window_title_changed,
    window_title_invalidated,
};

struct ActivityUpdate {
    UpdateKind kind;

    std::optional<std::string> window_address;
    std::optional<std::string> app_name;
    std::optional<std::string> title;
};
