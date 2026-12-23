#include "activity/activity.hpp"
#include "tmux/tmux_context.hpp"
#include "tmux/tmux_event.hpp"
#include "wm/wm_ipc.hpp"

#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <optional>
#include <poll.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

volatile std::sig_atomic_t stopping = 0;

void request_stop(int)
{
    stopping = 1;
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
              << " window=" << context->window_address << " pid=" << context->window_pid
              << " client_pid=" << context->client_pid << " tty=" << context->client_tty << '\n';
}

}

int main()
try {
    // Unwind normally on Ctrl+C so the listener removes its socket file.
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    WMIPC wm;
    std::string path = "/tmp/padt-tmux-" + std::to_string(::getuid()) + ".sock";

    TmuxEventReader tmux_event(path);
    TmuxContextReader tmux;
    tmux.set_desktop(wm.desktop_state());
    std::cout << "[tmux] listening on " << path << std::endl;

    std::vector<pollfd> fds;
    while (!stopping) {
        fds = { { wm.fd(), POLLIN, 0 }, { tmux_event.fd(), POLLIN, 0 },
            { tmux.fd(), POLLIN, 0 } };
        const auto first_client = fds.size();
        tmux_event.append_client_fds(fds);
        int ready = ::poll(fds.data(), fds.size(), tmux.poll_timeout());

        if (ready == -1) {
            if (errno == EINTR) {
                continue;
            }

            perror("poll");
            return EXIT_FAILURE;
        }

        if (fds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            std::cerr << "Lost tmux listening socket\n";
            return EXIT_FAILURE;
        }
        const bool accepting = fds[1].revents & POLLIN;
        if (accepting) {
            tmux_event.accept_available();
        }
        bool focus_changed = false;
        for (std::size_t i = first_client; i < fds.size(); ++i) {
            if (fds[i].revents) {
                for (const auto& event : tmux_event.read_client(fds[i])) {
                    print_tmux_event(event);
                    focus_changed |= event.kind == TmuxEvent::Kind::focus;
                    tmux.notify(event);
                }
            }
        }
        const pollfd& pfd = fds.front();
        // POLLNVAL - fd value is invalid
        if (pfd.revents & POLLNVAL) {
            std::cerr << "Invalid compositor socket\n";
            return EXIT_FAILURE;
        }

        // POLLHUP - device has been disconnected
        // POLLERR - an error has occurred on the device or stream
        if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
            const auto result = wm.read_available();

            for (const ActivityUpdate& update : result.updates) {
                if (update.kind == UpdateKind::active_window_address_changed) {
                    focus_changed = true;
                }

                if (update.kind == UpdateKind::active_window_changed) {
                    focus_changed = true;
                    std::cout << "[desktop] focus app=" << std::quoted(update.app_name.value_or(""))
                              << " title=" << std::quoted(update.title.value_or("")) << '\n';
                }

                if (update.kind == UpdateKind::window_title_changed) {
                    std::cout << "[desktop] title window=" << update.window_address.value_or("")
                              << " title=" << std::quoted(update.title.value_or("")) << '\n';
                }
            }

            if (result.disconnected || (pfd.revents & (POLLHUP | POLLERR))) {
                std::cerr << "Compositor connection lost\n";
                return EXIT_FAILURE;
            }
        }
        // A terminal focus hook can arrive before the compositor event.
        if (focus_changed) {
            wm.refresh_desktop_state();
            if (tmux.set_desktop(wm.desktop_state())) {
                print_tmux_context(tmux.context());
            }
        }
        // Newly accepted hooks join the next poll. Process their queued messages
        // before publishing a query that became ready in the same wakeup.
        if (!accepting && tmux.process(fds[2].revents)) {
            print_tmux_context(tmux.context());
        }
        std::cout.flush();
    }

    return EXIT_SUCCESS;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return EXIT_FAILURE;
}
