#pragma once

#include <cstdint>
#include <optional>
#include <string>

// The on-disk fields shared by the journal and SQLite. Times are Unix milliseconds.
struct StoredInterval {
    std::string event_id;
    std::string kind;
    std::int64_t start_time;
    std::int64_t end_time;
    std::optional<std::string> app;
    std::optional<std::string> sub_app;
    std::optional<std::string> title;
    std::optional<std::string> cwd;
    std::optional<std::string> url;
    std::optional<std::string> tmux_session;
    std::optional<std::string> tmux_pane;
};
