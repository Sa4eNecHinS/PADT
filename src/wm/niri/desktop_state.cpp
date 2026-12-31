#include "wm/niri/niri.hpp"

#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <utility>


namespace {

using nlohmann::json;

std::uint64_t id(const json& value)
{
    if (!value.is_number_unsigned()) {
        throw std::invalid_argument("invalid Niri id");
    }
    return value.get<std::uint64_t>();
}

std::optional<std::uint64_t> optional_id(const json& value)
{
    if (value.is_null()) {
        return std::nullopt;
    }
    return id(value);
}

std::optional<std::string> text(const json& object, const char* field)
{
    const auto it = object.find(field);
    if (it == object.end() || it->is_null()) {
        return std::nullopt;
    }
    return it->get<std::string>();
}

}

DesktopState NiriEventStream::desktop() const
{
    DesktopState state;
    state.wm = WMKind::niri;
    if (!have_workspaces_ || !have_windows_ || overview_) {
        return state;
    }

    // Keyboard focus is authoritative, not the workspace's selected window.
    // In particular, workspace activation can precede WindowFocusChanged.
    if (focused_window_) {
        const auto it = windows_.find(*focused_window_);
        if (it != windows_.end()) {
            const auto& window = it->second;
            state.workspace = WorkspaceOccupancy::Occupied;
            state.window_id = std::to_string(*focused_window_);
            state.app = window.app;
            state.title = window.title;
            state.pid = window.pid;
        }
        return state;
    }
    if (!focused_workspace_ || !active_windows_.contains(*focused_workspace_)) {
        return state;
    }

    // A selected window may not have arrived yet. Conversely, a cleared
    // selection doesn't mean all windows have left this workspace.
    bool uncertain = active_windows_.at(*focused_workspace_).has_value();
    for (const auto& [window_id, window] : windows_) {
        if (window.workspace == focused_workspace_) {
            state.workspace = WorkspaceOccupancy::Occupied;
            return state;
        }
        if (!window.workspace || !active_windows_.contains(*window.workspace)) {
            uncertain = true; // A move or dynamic workspace removal is in flight.
        }
    }
    if (!uncertain) {
        state.workspace = WorkspaceOccupancy::Empty;
    }
    return state;
}

std::optional<DesktopState> NiriEventStream::apply(std::string_view line, std::vector<std::string>* closed_windows)
{
    const auto event = json::parse(line, nullptr, false);
    if (!subscribed_) {
        if (!event.contains("Ok") || event.at("Ok") != "Handled") {
            throw std::runtime_error("Niri EventStream subscription failed: " + std::string(line));
        }
        subscribed_ = true;
        return std::nullopt;
    }
    if (!event.is_object() || event.size() != 1) {
        std::cerr << "[niri] invalid event line\n";
        return std::nullopt;
    }
    const auto& name = event.begin().key();
    const auto& data = event.begin().value();
    auto read_window = [](const json& value) {
        Window window;
        if (value.contains("workspace_id")) {
            window.workspace = optional_id(value.at("workspace_id"));
        }
        window.app = text(value, "app_id");
        window.title = text(value, "title");
        if (value.contains("pid") && value.at("pid").is_number_unsigned()) {
            const auto pid = value.at("pid").get<std::uint64_t>();
            if (pid > 0 && pid <= std::numeric_limits<pid_t>::max()) {
                window.pid = static_cast<pid_t>(pid);
            }
        }
        return window;
    };
    try {
        if (name == "WindowsChanged") {
            std::map<Id, Window> windows;
            std::optional<Id> focused_window;
            for (const auto& value : data.at("windows").get_ref<const json::array_t&>()) {
                const auto key = id(value.at("id"));
                const bool focused = value.at("is_focused").get<bool>();
                if (!windows.emplace(key, read_window(value)).second || (focused && focused_window)) {
                    throw std::invalid_argument("ambiguous window snapshot");
                }
                if (focused) {
                    focused_window = key;
                }
            }
            if (closed_windows) {
                for (const auto& [key, window] : windows_) {
                    if (!windows.contains(key)) {
                        closed_windows->push_back(std::to_string(key));
                    }
                }
            }
            windows_ = std::move(windows);
            focused_window_ = focused_window;
            have_windows_ = true;
        } else if (name == "WindowOpenedOrChanged") {
            const auto& value = data.at("window");
            const auto key = id(value.at("id"));
            const bool focused = value.at("is_focused").get<bool>();
            windows_.insert_or_assign(key, read_window(value));
            // Newly opened focused windows need not get a separate focus event.
            if (focused) {
                focused_window_ = key;
            } else if (focused_window_ == key) {
                focused_window_.reset();
            }
        } else if (name == "WindowClosed") {
            const auto key = id(data.at("id"));
            if (closed_windows) {
                closed_windows->push_back(std::to_string(key));
            }
            windows_.erase(key);
            if (focused_window_ == key) {
                focused_window_.reset();
            }
            for (auto& [workspace, active] : active_windows_) {
                if (active == key) {
                    active.reset();
                }
            }
        } else if (name == "WindowFocusChanged") {
            focused_window_ = optional_id(data.at("id"));
        } else if (name == "WorkspacesChanged") {
            active_windows_.clear();
            focused_workspace_.reset();
            for (const auto& value : data.at("workspaces").get_ref<const json::array_t&>()) {
                const auto key = id(value.at("id"));
                const bool focused = value.at("is_focused").get<bool>();
                const auto active = optional_id(value.at("active_window_id"));
                if (!active_windows_.emplace(key, active).second || (focused && focused_workspace_)) {
                    throw std::invalid_argument("ambiguous workspace snapshot");
                }
                if (focused) {
                    focused_workspace_ = key;
                }
            }
            have_workspaces_ = true;
        } else if (name == "WorkspaceActivated") {
            // Other outputs also have active workspaces, but not keyboard focus.
            if (data.at("focused").get<bool>()) {
                focused_workspace_ = id(data.at("id"));
            }
        } else if (name == "WorkspaceActiveWindowChanged") {
            const auto it = active_windows_.find(id(data.at("workspace_id")));
            if (it != active_windows_.end()) {
                it->second = optional_id(data.at("active_window_id"));
            }
        } else if (name == "OverviewOpenedOrClosed") {
            overview_ = data.at("is_open").get<bool>();
        } else {
            return std::nullopt; // Includes debounced WindowFocusTimestampChanged.
        }
    } catch (const std::exception&) {
        std::cerr << "[niri] invalid " << name << " event\n";
        // Never interpret a partially decoded replacement as an empty map.
        if (name == "WindowsChanged") {
            have_windows_ = false;
        } else if (name == "WorkspacesChanged") {
            have_workspaces_ = false;
        } else {
            return std::nullopt;
        }
    }
    return desktop();
}
