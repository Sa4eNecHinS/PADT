#include "activity/activity.hpp"
#include "activity/activity_tracker.hpp"
#include "activity/idle_tracker.hpp"
#include "browser/browser_context.hpp"
#include "idle_config.hpp"
#include "storage/interval_store.hpp"
#include "tmux/tmux_context.hpp"
#include "tmux/tmux_event.hpp"
#include "wm/wm_ipc.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <optional>
#include <poll.h>
#include <span>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace {

volatile std::sig_atomic_t stopping = 0;

void request_stop(int)
{
    stopping = 1;
}

struct ObservationTime {
    Timestamp wall = std::chrono::system_clock::now();
    IdleTracker::Clock::time_point steady = IdleTracker::Clock::now();
};

int wait_for_events(std::vector<pollfd>& fds, std::initializer_list<int> timeouts)
{
    int timeout = -1;
    for (const int delay : timeouts) {
        if (delay >= 0 && (timeout < 0 || delay < timeout)) {
            timeout = delay;
        }
    }
    const timespec delay { timeout / 1000, (timeout % 1000) * 1000000L };

    // Atomically unblock stop signals when waiting, so a signal just before an
    // indefinite wait cannot leave the daemon asleep. Don't mask them in tmux.
    sigset_t stop_signals, previous;
    ::sigemptyset(&stop_signals);
    ::sigaddset(&stop_signals, SIGINT);
    ::sigaddset(&stop_signals, SIGTERM);
    ::sigprocmask(SIG_BLOCK, &stop_signals, &previous);
    const int ready = stopping ? 0
                               : ::ppoll(fds.data(), fds.size(), timeout < 0 ? nullptr : &delay, &previous);
    const int error = errno;
    ::sigprocmask(SIG_SETMASK, &previous, nullptr);
    errno = error;
    return ready;
}

void print_workspace(const std::optional<DesktopState>& desktop)
{
    const auto workspace = desktop ? desktop->workspace : WorkspaceOccupancy::Unknown;
    std::cout << "[desktop] workspace="
              << (workspace == WorkspaceOccupancy::Empty             ? "empty"
                         : workspace == WorkspaceOccupancy::Occupied ? "occupied"
                                                                     : "unknown")
              << " window=" << (desktop ? desktop->window_id.value_or("none") : "none") << '\n';
}

void print_tmux_event(const TmuxEvent& event)
{
    switch (event.kind) {
    case TmuxEvent::Kind::changed:
        std::cout << "[tmux] tmux-changed\n";
        return;
    case TmuxEvent::Kind::focus:
        std::cout << "[tmux] tmux-changed (focus)\n";
        return;
    case TmuxEvent::Kind::preexec:
        std::cout << "[zsh] preexec";
        break;
    case TmuxEvent::Kind::precmd:
        std::cout << "[zsh] precmd";
        break;
    case TmuxEvent::Kind::chpwd:
        std::cout << "[zsh] chpwd";
        break;
    }
    std::cout << " pane=" << event.pane_id << '\n';
}

void print_tmux_context(const std::optional<TmuxContext>& context)
{
    if (!context) {
        std::cout << "[tmux] no active client or context unavailable\n";
        return;
    }
    std::cout << "[tmux] session=" << std::quoted(context->session)
              << " pane=" << context->pane_id
              << " command=" << std::quoted(context->command)
              << " cwd=" << std::quoted(context->cwd)
              << " window=" << context->window_id << " pid=" << context->window_pid
              << " client_pid=" << context->client_pid << " tty=" << context->client_tty << '\n';
}

void print_interval(Timestamp from, Timestamp to)
{
    using namespace std::chrono;
    const auto start = floor<milliseconds>(from);
    const auto end = floor<milliseconds>(to);
    std::cout << " start=" << start << "Z end=" << end << "Z duration=" << end - start;
}

void complete_activity(IntervalStore& store, const std::optional<Activity>& activity)
{
    if (!activity) {
        return;
    }
    store.save(*activity);
    const auto& context = activity->context;
    std::cout << "[activity]";
    print_interval(activity->start_time, activity->end_time);
    std::cout << " window=" << context.window_id << " app=" << std::quoted(context.app);
    if (context.tmux_session) {
        std::cout << " session=" << std::quoted(*context.tmux_session)
                  << " pane=" << context.tmux_pane.value_or("")
                  << " sub_app=" << std::quoted(context.sub_app.value_or(""))
                  << " cwd=" << std::quoted(context.cwd.value_or(""));
    }
    std::cout << " title=" << std::quoted(context.title.value_or("")) << '\n';
}

void observe_idle(IdleTracker& idle, IntervalStore& store, bool empty, ObservationTime at)
{
    using namespace std::chrono;
    const auto previous = idle.state();
    if (const auto interval = idle.observe(empty, at.wall, at.steady)) {
        store.save(*interval);
        std::cout << "[idle]";
        print_interval(interval->start_time, interval->end_time);
        std::cout << '\n';
    } else if (previous != idle.state()) {
        const auto status = idle.state() == IdleTracker::State::Pending ? "pending"
            : idle.state() == IdleTracker::State::Idle                  ? "confirmed"
                                                                        : "unclassified";
        std::cout << "[idle] " << status << " at=" << floor<milliseconds>(at.wall) << "Z\n";
    }
}

void observe_activity(ActivityTracker& tracker, IdleTracker& idle, IntervalStore& store,
    const std::optional<DesktopState>& desktop, const TmuxContextReader& tmux,
    BrowserContextReader& browser, ObservationTime at)
{
    const bool empty = desktop && desktop->workspace == WorkspaceOccupancy::Empty;
    if (empty || !desktop || !desktop->window_id || desktop->window_id->empty()) {
        complete_activity(store, tracker.finish(at.wall));
        observe_idle(idle, store, empty, at);
        return;
    }
    observe_idle(idle, store, false, at);

    ActivityContext context;
    context.window_id = *desktop->window_id;
    context.pid = desktop->pid;
    context.app = desktop->app.value_or("");
    context.title = desktop->title;
    auto browser_observation = browser.observe(*desktop);
    if (auto& tab = browser_observation.context) {
        context.browser_tab = tab->tab;
        context.url = std::move(tab->url);
        context.title = std::move(tab->title);
    }

    auto resolution = ContextResolution::Unavailable;
    if (tmux.pending()) {
        resolution = ContextResolution::Pending;
    } else if (const auto& client = tmux.context()) {
        resolution = ContextResolution::Resolved;
        context.sub_app = client->command;
        context.cwd = client->cwd;
        context.tmux_session = client->session;
        context.tmux_pane = client->pane_id;
    }
    complete_activity(store, tracker.observe(std::move(context), resolution, at.wall, browser_observation.status));
}

}

int main(int argc, char* argv[])
try {
    const auto threshold = idle_threshold(argc, argv);
    std::cout << "[idle] threshold=" << threshold << '\n';
    IdleTracker idle(threshold);
    // Unwind normally on Ctrl+C so the listener removes its socket file.
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    // Titles and working directories are private, including SQLite sidecar files.
    ::umask(0077);
    IntervalStore store;
    const ObservationTime startup;
    WMIPC wm;
    std::string path = "/tmp/padt-tmux-" + std::to_string(::getuid()) + ".sock";

    TmuxEventReader tmux_event(path);
    TmuxContextReader tmux;
    BrowserContextReader browser;
    tmux.set_desktop(wm.desktop_state());
    ActivityTracker tracker;
    print_workspace(wm.desktop_state());
    observe_activity(tracker, idle, store, wm.desktop_state(), tmux, browser, startup);
    std::cout << "[tmux] listening on " << path << std::endl;

    int exit_status = EXIT_SUCCESS;
    std::vector<pollfd> fds;
    while (!stopping) {
        fds = { { wm.fd(), POLLIN, 0 }, { tmux_event.fd(), POLLIN, 0 },
            { tmux.fd(), POLLIN, 0 } };
        const auto first_client = fds.size();
        tmux_event.append_client_fds(fds);
        const auto first_browser = fds.size();
        browser.append_fds(fds);
        const int ready = wait_for_events(fds, { tmux.poll_timeout(),
            idle.poll_timeout(IdleTracker::Clock::now()), store.poll_timeout() });
        if (stopping) {
            break;
        }

        if (ready == -1) {
            if (errno == EINTR) {
                continue;
            }

            perror("poll");
            exit_status = EXIT_FAILURE;
            break;
        }

        const ObservationTime observed_at;
        if (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            std::cerr << "Lost tmux listening socket\n";
            exit_status = EXIT_FAILURE;
            break;
        }
        const bool accepting = fds[1].revents & POLLIN;
        if (accepting) {
            tmux_event.accept_available();
        }
        bool refresh_desktop = false;
        for (std::size_t i = first_client; i < first_browser; ++i) {
            if (fds[i].revents) {
                for (const auto& event : tmux_event.read_client(fds[i])) {
                    print_tmux_event(event);
                    refresh_desktop |= event.kind == TmuxEvent::Kind::focus;
                    tmux.notify(event);
                }
            }
        }
        const pollfd& pfd = fds.front();
        // POLLNVAL - fd value is invalid
        if (pfd.revents & POLLNVAL) {
            std::cerr << "Invalid compositor socket\n";
            exit_status = EXIT_FAILURE;
            break;
        }

        // A terminal focus hook can arrive before the compositor event.
        if (refresh_desktop || (pfd.revents & (POLLIN | POLLHUP | POLLERR))) {
            const auto result = wm.read_available(refresh_desktop);
            const bool disconnected = result.disconnected || (pfd.revents & (POLLHUP | POLLERR));
            std::optional<Activity> closed_activity;
            for (std::size_t i = 0; i < result.updates.size(); ++i) {
                const auto& update = result.updates[i];
                if (const auto* closed = std::get_if<DesktopWindowClosed>(&update)) {
                    browser.window_closed(closed->id);
                    if (auto activity = tracker.finish_window(closed->id, observed_at.wall)) {
                        closed_activity = std::move(activity);
                    }
                    continue;
                }
                const auto& desktop = std::get<std::optional<DesktopState>>(update);
                print_workspace(desktop);
                complete_activity(store, std::exchange(closed_activity, std::nullopt));
                if (tmux.set_desktop(desktop)) {
                    print_tmux_context(tmux.context());
                }
                // Preserve intermediate focus changes before resolving tmux
                // for the last window in this wakeup.
                if (disconnected || i + 1 < result.updates.size()) {
                    observe_activity(tracker, idle, store, desktop, tmux, browser, observed_at);
                }
            }
            complete_activity(store, closed_activity);

            if (disconnected) {
                std::cerr << "Compositor connection lost\n";
                exit_status = EXIT_FAILURE;
                break;
            }
        }

        // Newly accepted hooks join the next poll. Process their queued messages
        // before publishing a query that became ready in the same wakeup.
        if (!accepting && tmux.process(fds[2].revents)) {
            print_tmux_context(tmux.context());
        }
        // Use the compositor's latest focus for each individual browser frame.
        const auto observe = [&] {
            observe_activity(tracker, idle, store, wm.desktop_state(), tmux, browser, observed_at);
        };
        browser.process(std::span(fds).subspan(first_browser), observe);
        observe();
        if (store.poll_timeout() == 0) {
            store.retry();
        }
        std::cout.flush();
    }

    observe_activity(tracker, idle, store, std::nullopt, tmux, browser, ObservationTime { });
    // A shutdown without a final interval may precede the next recovery deadline.
    store.retry();
    return exit_status;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return EXIT_FAILURE;
}
