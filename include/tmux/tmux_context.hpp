#pragma once

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <sys/types.h>

struct TmuxEvent;

struct TmuxContext {
    std::string session;
    std::string pane_id;
    std::string command;
    std::string cwd;

    bool operator==(const TmuxContext&) const = default;
};

class TmuxContextReader {
private:
    using Clock = std::chrono::steady_clock;

    int fd_ = -1;
    pid_t child_ = -1;
    std::string output_;
    bool pending_ = false;
    std::map<std::string, unsigned> launch_retries_;
    Clock::time_point deadline_ = Clock::now(); // Check for an already attached client at startup.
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
    const std::optional<TmuxContext>& context() const noexcept { return context_; }

    void notify(const TmuxEvent& event);
    // Called after poll(), including timeouts. Returns true on a context change.
    bool process(short revents);
};
