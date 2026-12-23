#include "activity/activity_tracker.hpp"

#include <chrono>
#include <source_location>
#include <stdexcept>
#include <utility>

namespace {

using namespace std::chrono_literals;
using enum ContextResolution;

void check(bool condition, std::source_location source = std::source_location::current())
{
    if (!condition) {
        throw std::runtime_error("unexpected activity interval at line " + std::to_string(source.line()));
    }
}

ActivityContext desktop(std::string address)
{
    ActivityContext context;
    context.window_address = std::move(address);
    context.pid = 42;
    context.app = "ghostty";
    context.title = "initial";
    return context;
}

void tracked_work()
{
    ActivityTracker tracker;
    const Timestamp t {};
    auto shell = desktop("0xa");
    check(!tracker.observe(shell, Pending, t));
    shell.tmux_session = "work";
    shell.tmux_pane = "%0";
    shell.cwd = "/home";
    shell.sub_app = "zsh";
    check(!tracker.observe(shell, Resolved, t + 200ms));
    check(!tracker.observe(shell, Resolved, t + 1s));

    auto metadata = desktop("0xa");
    metadata.title = "updated";
    check(!tracker.observe(metadata, Pending, t + 2s));
    shell.title = metadata.title;
    check(!tracker.observe(shell, Resolved, t + 3s));

    shell.sub_app = "nvim";
    auto interval = tracker.observe(shell, Resolved, t + 4s);
    check(interval && interval->start_time == t && interval->end_time == t + 4s);
    check(interval->context.title == "updated" && interval->context.app == "ghostty"
        && interval->context.sub_app == "zsh");

    shell.cwd = "/tmp";
    interval = tracker.observe(shell, Resolved, t + 5s);
    check(interval && interval->start_time == t + 4s && interval->end_time == t + 5s);
    check(interval->context.cwd == "/home" && interval->context.sub_app == "nvim");
    shell.tmux_pane = "%1";
    interval = tracker.observe(shell, Resolved, t + 6s);
    check(interval && interval->context.tmux_pane == "%0" && interval->start_time == t + 5s);
    shell.tmux_session = "other";
    interval = tracker.observe(shell, Resolved, t + 7s);
    check(interval && interval->context.tmux_session == "work" && interval->start_time == t + 6s);

    // Different address, same process. Repeated pending observations must not
    // move the boundary or emit a temporary desktop-only interval.
    interval = tracker.observe(desktop("0xb"), Pending, t + 8s);
    check(interval && interval->start_time == t + 7s && interval->end_time == t + 8s);
    check(!tracker.observe(desktop("0xb"), Pending, t + 9s));
    shell.window_address = "0xb";
    check(!tracker.observe(shell, Resolved, t + 10s));
    check(!tracker.observe(desktop("0xb"), Pending, t + 11s));
    const auto last = tracker.finish(t + 12s);
    check(last && last->start_time == interval->end_time && last->end_time == t + 12s);
    check(last->context.tmux_session == "other" && last->context.sub_app == "nvim");
    check(!tracker.finish(t + 13s));
}

void association_changes()
{
    ActivityTracker tracker;
    const Timestamp t {};
    const auto window = desktop("0xa");
    check(!tracker.observe(window, Unavailable, t));
    auto shell = window;
    shell.tmux_session = "work";
    shell.tmux_pane = "%0";
    shell.sub_app = "zsh";
    shell.cwd = "/tmp";
    check(!tracker.observe(window, Pending, t + 1s));
    const auto before = tracker.observe(shell, Resolved, t + 2s);
    check(before && !before->context.tmux_session && before->start_time == t);
    check(!tracker.observe(window, Pending, t + 3s));
    const auto attached = tracker.observe(window, Unavailable, t + 4s);
    check(attached && attached->start_time == before->end_time && attached->context.tmux_session == "work");
    const auto after = tracker.finish(t + 5s);
    check(after && after->start_time == attached->end_time && !after->context.sub_app);
}

void desktop_only()
{
    ActivityTracker tracker;
    const Timestamp t {};
    check(!tracker.finish(t));
    auto window = desktop("0xa");
    check(!tracker.observe(window, Pending, t));
    check(!tracker.observe(window, Unavailable, t + 1s));
    window.title = "new title";
    check(!tracker.observe(window, Unavailable, t + 2s));
    const auto first = tracker.observe(desktop("0xb"), Pending, t + 3s);
    check(first && first->context.title == window.title && !first->context.tmux_pane);
    check(first->start_time == t && first->end_time == t + 3s);
    const auto second = tracker.observe(desktop("0xc"), Pending, t + 4s);
    check(second && second->start_time == first->end_time && second->end_time == t + 4s);
    const auto last = tracker.finish(t + 5s);
    check(last && last->start_time == second->end_time && !last->context.sub_app);
}

}

int main()
{
    tracked_work();
    association_changes();
    desktop_only();
}
