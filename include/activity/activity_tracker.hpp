#pragma once

#include "activity/activity.hpp"

enum class ContextResolution { Pending, Resolved, Unavailable };

class ActivityTracker {
private:
    std::optional<ActivityContext> current_;
    Timestamp start_time_ {};
    bool awaiting_initial_context_ = false;

public:
    // Return only completed intervals. The caller supplies the observation time.
    std::optional<Activity> observe(ActivityContext context, ContextResolution resolution, Timestamp at);
    std::optional<Activity> finish(Timestamp at);
};
