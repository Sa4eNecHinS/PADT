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

ActivityContext desktop(std::string id)
{
    ActivityContext context;
    context.window_id = std::move(id);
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

    // Different id, same process. Repeated pending observations must not
    // move the boundary or emit a temporary desktop-only interval.
    interval = tracker.observe(desktop("0xb"), Pending, t + 8s);
    check(interval && interval->start_time == t + 7s && interval->end_time == t + 8s);
    check(!tracker.observe(desktop("0xb"), Pending, t + 9s));
    shell.window_id = "0xb";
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

void browser_boundaries_during_pending_tmux()
{
    ActivityTracker tracker;
    const Timestamp t {};
    auto context = desktop("0xa");
    context.tmux_session = "work";
    context.browser_tab = BrowserTab { 1, 2, 3 };
    context.url = "https://example.test/";
    check(!tracker.observe(context, Resolved, t));

    auto pending = context;
    pending.tmux_session.reset();
    pending.title = "new title";
    check(!tracker.observe(pending, Pending, t + 1s));
    pending.browser_tab->tab = 4;
    const auto first = tracker.observe(pending, Pending, t + 2s);
    check(first && first->context.title == "new title" && first->context.browser_tab->tab == 3);
    check(first->context.tmux_session == "work" && first->context.url == pending.url);

    pending.browser_tab.reset();
    pending.url.reset();
    const auto second = tracker.observe(pending, Pending, t + 3s);
    check(second && second->context.browser_tab->tab == 4 && second->context.tmux_session == "work");
    const auto desktop_only = tracker.observe(pending, Unavailable, t + 4s);
    check(desktop_only && !desktop_only->context.url && desktop_only->context.tmux_session == "work");
    const auto last = tracker.finish(t + 5s);
    check(last && !last->context.url && !last->context.tmux_session);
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

void delayed_browser_context()
{
    ActivityTracker tracker;
    const Timestamp t {};
    const auto window = desktop("0xa");
    auto tab = window;
    tab.browser_tab = BrowserTab { 1, 2, 3 };
    tab.title = "browser title";
    tab.url = "https://example.test/";
    check(!tracker.observe(window, Unavailable, t));
    check(!tracker.observe(tab, Unavailable, t + 1s));
    check(!tracker.observe(window, Unavailable, t + 2s, BrowserContextStatus::Pending));

    auto other = desktop("0xb");
    const auto before = tracker.observe(other, Unavailable, t + 3s, BrowserContextStatus::Pending);
    check(before && before->start_time == t && before->end_time == t + 3s);
    check(before->context.title == tab.title && before->context.url == tab.url);
    auto last = tracker.observe(window, Unavailable, t + 4s, BrowserContextStatus::Pending);
    check(last && last->context.title == other.title && !last->context.url);
    check(!tracker.observe(tab, Unavailable, t + 5s));

    // Real loss is different from pending. Recovery must not retroactively
    // apply the URL to the period when the connection was down.
    last = tracker.observe(window, Unavailable, t + 6s);
    check(last && last->start_time == t + 4s && last->context.url == tab.url);
    last = tracker.observe(tab, Unavailable, t + 7s);
    check(last && last->start_time == t + 6s && !last->context.url);
    check(!tracker.finish_window("0xb", t + 8s));
    last = tracker.finish_window("0xa", t + 9s);
    check(last && last->start_time == t + 7s && last->context.url == tab.url);
}

void initial_browser_url(std::optional<std::string> missing_url)
{
    ActivityTracker tracker;
    const Timestamp t {};
    auto tab = desktop("0xa");
    tab.browser_tab = BrowserTab { 1, 2, 3 };
    tab.url = "about:blank";
    check(!tracker.observe(tab, Unavailable, t));

    tab.browser_tab->tab = 4;
    tab.url = missing_url;
    auto before = tracker.observe(tab, Unavailable, t + 8ms);
    check(before && before->start_time == t && before->end_time == t + 8ms);
    check(before->context.browser_tab->tab == 3 && before->context.url == "about:blank");
    check(!tracker.observe(tab, Unavailable, t + 12ms));
    tab.url = "about:blank";
    check(!tracker.observe(tab, Unavailable, t + 17ms));

    tab.url = "";
    tab.title = "updated";
    check(!tracker.observe(tab, Unavailable, t + 20ms));
    tab.url.reset();
    check(!tracker.observe(tab, Unavailable, t + 21ms));
    tab.url = "https://example.test/";
    before = tracker.observe(tab, Unavailable, t + 30ms);
    check(before && before->start_time == t + 8ms && before->end_time == t + 30ms);
    check(before->context.browser_tab->tab == 4 && before->context.url == "about:blank"
        && before->context.title == "updated");

    auto unresolved = tab;
    unresolved.browser_tab->tab = 5;
    unresolved.url = "";
    before = tracker.observe(unresolved, Unavailable, t + 40ms);
    check(before && before->start_time == t + 30ms && before->end_time == t + 40ms
        && before->context.url == tab.url);

    before = tracker.observe(desktop("0xa"), Unavailable, t + 50ms);
    check(before && before->start_time == t + 40ms && before->end_time == t + 50ms
        && before->context.browser_tab->tab == 5 && !before->context.url);
    unresolved.url = tab.url;
    before = tracker.observe(unresolved, Unavailable, t + 60ms);
    check(before && before->start_time == t + 50ms && before->end_time == t + 60ms
        && !before->context.browser_tab && !before->context.url);
}

}

int main()
{
    tracked_work();
    association_changes();
    browser_boundaries_during_pending_tmux();
    desktop_only();
    delayed_browser_context();
    initial_browser_url("");
    initial_browser_url(std::nullopt);
}
