#pragma once

#include "activity/activity.hpp"

#include <string_view>

enum class ContextResolution { Pending, Resolved, Unavailable };

class ActivityTracker {
private:
    std::optional<ActivityContext> current_;
    Timestamp start_time_ {};
    bool awaiting_initial_tmux_ = false;
    bool awaiting_initial_browser_ = false;

public:
    // Return only completed intervals. The caller supplies the observation time.
    std::optional<Activity> observe(ActivityContext context, ContextResolution tmux, Timestamp at,
        BrowserContextStatus browser = BrowserContextStatus::Observed);
    std::optional<Activity> finish(Timestamp at);
    std::optional<Activity> finish_window(std::string_view window_id, Timestamp at);
};
