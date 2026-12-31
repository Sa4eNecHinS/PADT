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
    ActivityContext context, ContextResolution tmux, Timestamp at, BrowserContextStatus browser)
{
    if (context.url && context.url->empty()) {
        context.url.reset();
    }
    const bool unchanged_window = current_ && same_window(*current_, context);
    bool awaiting_tmux = tmux == ContextResolution::Pending;
    bool awaiting_browser = !context.browser_tab;
    if (unchanged_window) {
        if (browser == BrowserContextStatus::Pending && current_->browser_tab) {
            // Hold the last coherent browser observation only within this
            // desktop focus interval, never across a focus boundary.
            context.browser_tab = current_->browser_tab;
            context.url = current_->url;
            context.title = current_->title;
        }
        const bool same_tab = current_->browser_tab == context.browser_tab;
        // An incomplete observation cannot clear an already known URL for
        // the same tab. An actual context loss has no matching tab identity.
        if (same_tab && context.browser_tab && !context.url) {
            context.url = current_->url;
        }
        // Fill in the first browser result after a desktop focus change, and
        // the first known URL for a tab whose activation had no URL.
        const bool same_browser = (same_tab && (current_->url == context.url || !current_->url))
            || (awaiting_initial_browser_ && context.browser_tab);
        awaiting_browser = awaiting_initial_browser_ && !context.browser_tab;

        const bool same_terminal = awaiting_tmux || awaiting_initial_tmux_ || same_tmux(*current_, context);
        if (awaiting_tmux) {
            // A pending tmux query must not hide a browser boundary or discard
            // the last available tmux result for this desktop window.
            context.sub_app = current_->sub_app;
            context.cwd = current_->cwd;
            context.tmux_session = current_->tmux_session;
            context.tmux_pane = current_->tmux_pane;
            awaiting_tmux = awaiting_initial_tmux_;
        }
        if (same_browser && same_terminal) {
            current_ = std::move(context);
            awaiting_initial_tmux_ = awaiting_tmux;
            awaiting_initial_browser_ = awaiting_browser;
            return std::nullopt;
        }
    }

    // A window switch is already a boundary. Fill in the first result in place
    // so the query latency is part of this window, not the previous one.
    auto completed = finish(at);
    current_ = std::move(context);
    start_time_ = at;
    awaiting_initial_tmux_ = awaiting_tmux;
    awaiting_initial_browser_ = awaiting_browser;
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

std::optional<Activity> ActivityTracker::finish_window(std::string_view window_id, Timestamp at)
{
    return current_ && current_->window_id == window_id ? finish(at) : std::nullopt;
}
