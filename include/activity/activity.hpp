#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <sys/types.h>

using Timestamp = std::chrono::system_clock::time_point;

// WebExtension IDs are scoped to a native connection or a known continuation
// of that browser stream, never to the browser process as a whole.
struct BrowserTab {
    std::uint64_t connection;
    std::uint64_t window;
    std::uint64_t tab;

    bool operator==(const BrowserTab&) const = default;
};

// A live paired window can temporarily lack an active-tab observation. This
// is different from observing that browser context is no longer available.
enum class BrowserContextStatus { Observed, Pending };

struct ActivityContext {
    std::string window_id;
    std::optional<pid_t> pid;
    std::string app;
    std::optional<std::string> title;
    std::optional<std::string> sub_app;
    std::optional<std::string> cwd;
    std::optional<std::string> tmux_session;
    std::optional<std::string> tmux_pane;
    std::optional<BrowserTab> browser_tab;
    std::optional<std::string> url;
};

struct Activity {
    ActivityContext context;
    Timestamp start_time;
    Timestamp end_time;
};

enum class UpdateKind {
    workspace_invalidated,
    window_closed,
    active_window_changed,
    active_window_id_changed,
    window_title_changed,
    window_title_invalidated,
};

struct ActivityUpdate {
    UpdateKind kind;

    std::optional<std::string> window_id;
    std::optional<std::string> app_name;
    std::optional<std::string> title;
};
