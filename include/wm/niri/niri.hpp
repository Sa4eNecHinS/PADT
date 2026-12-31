#pragma once

#include "wm/desktop_state.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string_view>
#include <vector>

int connect_niri_events();

// One connection owns one replica. Workspace selection and keyboard focus
// are separate in Niri, especially with several outputs or a layer surface.
class NiriEventStream {
public:
    // Consume a complete JSON line, including the initial subscription reply.
    std::optional<DesktopState> apply(std::string_view line, std::vector<std::string>* closed_windows = nullptr);

private:
    using Id = std::uint64_t;
    struct Window {
        std::optional<Id> workspace;
        std::optional<std::string> app;
        std::optional<std::string> title;
        std::optional<pid_t> pid;
    };

    bool subscribed_ = false;
    bool overview_ = false;
    bool have_windows_ = false;
    bool have_workspaces_ = false;
    std::map<Id, Window> windows_;
    std::map<Id, std::optional<Id>> active_windows_;
    std::optional<Id> focused_workspace_;
    std::optional<Id> focused_window_;

    DesktopState desktop() const;
};
