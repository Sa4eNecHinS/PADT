#include "notification.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <iostream>
#include <sys/wait.h>
#include <unistd.h>

void notify(NotificationLevel level, const std::string& message)
{
    const bool critical = level == NotificationLevel::SOS;
    const pid_t child = ::fork();
    if (child == -1) {
        std::perror("notify-send fork");
        return;
    }
    if (child == 0) {
        ::execlp("notify-send", "notify-send", "-a", "PADT", "-u", critical ? "critical" : "normal",
            "--", critical ? "PADT: SOS" : "PADT: Warning", message.c_str(), nullptr);
        std::perror("notify-send");
        ::_exit(127);
    }

    // A stalled notification service must not wedge tracking or shutdown.
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + seconds(1);
    int status;
    while (steady_clock::now() < deadline) {
        const auto result = ::waitpid(child, &status, WNOHANG);
        if (result == child) {
            if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
                std::cerr << "[notification] notify-send failed\n";
            }
            return;
        }
        if (result == -1 && errno != EINTR) {
            std::perror("notify-send waitpid");
            return;
        }
        ::usleep(10000);
    }
    ::kill(child, SIGKILL);
    while (::waitpid(child, &status, 0) == -1 && errno == EINTR) { }
    std::cerr << "[notification] notify-send timed out\n";
}
