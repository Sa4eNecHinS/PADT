#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <sys/types.h>

struct DesktopState;
struct TmuxEvent;

struct TmuxContext {
    std::string session;
    std::string pane_id;
    std::string command;
    std::string cwd;
    std::string window_address;
    pid_t window_pid = 0;
    pid_t client_pid = 0;
    std::string client_tty;

    bool operator==(const TmuxContext&) const = default;
};

class TmuxContextReader {
private:
    using Clock = std::chrono::steady_clock;

    int fd_ = -1;
    pid_t child_ = -1;
    std::string output_;
    pid_t window_pid_ = 0;
    std::string window_address_;
    pid_t previous_client_pid_ = 0;
    std::uint64_t generation_ = 0;
    std::uint64_t query_generation_ = 0;
    std::map<std::string, unsigned> launch_retries_;
    Clock::time_point deadline_ = Clock::time_point::max();
    std::optional<Clock::time_point> focus_deadline_;
    std::optional<TmuxContext> context_;

    bool start_query();
    bool finish_query(bool cancel);
    void schedule_launch_retry();

public:
    TmuxContextReader() = default;
    ~TmuxContextReader();

    TmuxContextReader(const TmuxContextReader&) = delete;
    TmuxContextReader& operator=(const TmuxContextReader&) = delete;

    int fd() const noexcept { return fd_; }
    int poll_timeout() const;
    bool pending() const noexcept;
    const std::optional<TmuxContext>& context() const noexcept { return context_; }

    // Drop the previous association immediately, even for same-PID windows.
    bool set_desktop(const std::optional<DesktopState>& desktop);
    void notify(const TmuxEvent& event);
    // Called after poll(), including timeouts. Returns true on a context change.
    bool process(short revents);
};
