#include "activity/activity_tracker.hpp"

#include <utility>

namespace {

bool same_window(const ActivityContext& a, const ActivityContext& b)
{
    return a.window_id == b.window_id && a.pid == b.pid;
}

bool same_tmux(const ActivityContext& a, const ActivityContext& b)
{
    return a.tmux_session == b.tmux_session && a.tmux_pane == b.tmux_pane
        && a.sub_app == b.sub_app && a.cwd == b.cwd;
}

}

std::optional<Activity> ActivityTracker::observe(
    ActivityContext context, ContextResolution resolution, Timestamp at)
{
    const bool unchanged_window = current_ && same_window(*current_, context);
    if (unchanged_window) {
        const bool same_browser = current_->browser_tab == context.browser_tab
            && current_->url == context.url;
        if (resolution == ContextResolution::Pending) {
            // Metadata can change while the foreground command is being queried.
            if (same_browser) {
                current_->title = std::move(context.title);
                current_->app = std::move(context.app);
                return std::nullopt;
            }
            // A pending tmux query must not hide a browser boundary or discard
            // the last available tmux result for this desktop window.
            context.sub_app = current_->sub_app;
            context.cwd = current_->cwd;
            context.tmux_session = current_->tmux_session;
            context.tmux_pane = current_->tmux_pane;
        } else if (same_browser && (awaiting_initial_context_ || same_tmux(*current_, context))) {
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
    awaiting_initial_context_ = resolution == ContextResolution::Pending
        && (!unchanged_window || awaiting_initial_context_);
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
