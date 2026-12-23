#include "activity/activity.hpp"
#include "hyprland/desktop_state.hpp"
#include "hyprland/hypr_event.hpp"
#include "hyprland/hypr_socket2_sock.hpp"
#include "hyprland/hypr_socket_sock.hpp"
#include "tmux/tmux_event.hpp"

#include <cerrno>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <poll.h>
#include <unistd.h>

namespace {

void print_active_window()
{
    if (const auto response = request_hyprland_json("activewindow")) {
        std::cout << "active window -> " << *response << '\n';
    }
}

}

int main()
try {
    int socket_fd = connect_to_socket();
    HyprEventReader hypr_event(socket_fd);
    std::string path = "/tmp/padt-tmux-" + std::to_string(::getuid()) + ".sock";

    TmuxEventReader tmux_event(path);

    print_active_window();

    std::vector<pollfd> fds;
    while (true) {
        fds = { { hypr_event.fd(), POLLIN, 0 }, { tmux_event.fd(), POLLIN, 0 } };
        tmux_event.append_client_fds(fds);
        int ready = ::poll(fds.data(), fds.size(), -1);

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
        if (fds[1].revents & POLLIN) {
            tmux_event.accept_available();
        }
        // i=2, because after socat connected to padt socket (client_socket)
        // padt get a new fd for reading
        for (std::size_t i = 2; i < fds.size(); ++i) {
            if (fds[i].revents) {
                auto count = tmux_event.read_client(fds[i]);
                for (std::size_t n = 0; n < count; ++n) {
                    std::cout << "tmux-changed\n";
                }
            }
        }

        const pollfd& pfd = fds.front();
        // POLLNVAL - fd value is invalid
        if (pfd.revents & POLLNVAL) {
            std::cerr << "Invalid Hyprland socket\n";
            return EXIT_FAILURE;
        }

        // POLLHUP - device has been disconnected
        // POLLERR - an error has occurred on the device or stream
        if (pfd.revents & (POLLIN | POLLHUP | POLLERR)) {
            HyprReadResult result;

            try {
                result = hypr_event.read_available();
            } catch (const std::exception& e) {
                std::cerr << "Hyprland read error: "
                          << e.what() << '\n';
                return EXIT_FAILURE;
            }

            bool focus_changed = false;
            for (const HyprEvent& ev : result.events) {
                auto update = parse_activity(ev);

                if (!update) {
                    continue;
                }

                if (update->kind == UpdateKind::active_window_address_changed) {
                    focus_changed = true;
                }

                if (update->kind == UpdateKind::active_window_changed) {
                    std::cout << "update.kind -> active_window_changed\n";
                    std::cout << "      .app_name -> "
                              << update->app_name.value_or("no_app") << "\n";
                    std::cout << "      .title -> "
                              << update->title.value_or("no_title") << "\n\n";
                }

                if (update->kind == UpdateKind::window_title_changed) {
                    std::cout << "update.kind -> window_title_changed\n";
                    std::cout << "      .window_address -> "
                              << update->window_address.value_or("no_window_adress") << "\n";
                    std::cout << "      .title -> "
                              << update->title.value_or("no_title") << "\n\n";
                }
            }

            if (result.disconnected || (pfd.revents & (POLLHUP | POLLERR))) {
                std::cerr << "Hyprland connection lost\n";
                break;
            }
            if (focus_changed) {
                print_active_window();
            }
        }
    }

    return EXIT_FAILURE;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return EXIT_FAILURE;
}
