#pragma once

#include "activity/activity.hpp"

struct IdleInterval {
    Timestamp start_time;
    Timestamp end_time;
};

class IdleTracker {
public:
    using Clock = std::chrono::steady_clock;
    enum class State { Inactive, Pending, Idle };

    explicit IdleTracker(std::chrono::seconds threshold);

    State state() const noexcept { return state_; }
    int poll_timeout(Clock::time_point now) const;
    // Observe on every wakeup, including timeouts. End with empty=false on shutdown.
    std::optional<IdleInterval> observe(bool empty, Timestamp at, Clock::time_point now);

private:
    std::chrono::seconds threshold_;
    State state_ = State::Inactive;
    Timestamp start_ {};
    Clock::time_point deadline_ {};
};
