#include "activity/activity_tracker.hpp"

#include <utility>

namespace {

bool same_window(const ActivityContext& a, const ActivityContext& b)
{
    return a.window_address == b.window_address && a.pid == b.pid;
}

bool same_work(const ActivityContext& a, const ActivityContext& b)
{
    return a.tmux_session == b.tmux_session && a.tmux_pane == b.tmux_pane
        && a.sub_app == b.sub_app && a.cwd == b.cwd;
}

}

std::optional<Activity> ActivityTracker::observe(
    ActivityContext context, ContextResolution resolution, Timestamp at)
{
    if (current_ && same_window(*current_, context)) {
        if (resolution == ContextResolution::Pending) {
            // Metadata can change while the foreground command is being queried.
            current_->title = std::move(context.title);
            current_->app = std::move(context.app);
            return std::nullopt;
        }
        if (awaiting_initial_context_ || same_work(*current_, context)) {
            current_ = std::move(context);
            awaiting_initial_context_ = false;
            return std::nullopt;
        }
    }

    // A window switch is already a boundary. Fill in the first result in place
    // so the query latency is part of this window, not the previous one.
    auto completed = finish(at);
    current_ = std::move(context);
    start_time_ = at;
    awaiting_initial_context_ = resolution == ContextResolution::Pending;
    return completed;
}

std::optional<Activity> ActivityTracker::finish(Timestamp at)
{
    if (!current_) {
        return std::nullopt;
    }
    Activity completed { std::move(*current_), start_time_, at };
    current_.reset();
    return completed;
}
