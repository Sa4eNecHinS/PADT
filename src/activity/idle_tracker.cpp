#include "activity/idle_tracker.hpp"

#include <algorithm>
#include <limits>

IdleTracker::IdleTracker(std::chrono::seconds threshold)
    : threshold_(threshold)
{
}

int IdleTracker::poll_timeout(Clock::time_point now) const
{
    if (state_ != State::Pending) {
        return -1;
    }
    using namespace std::chrono;
    const auto remaining = ceil<milliseconds>(deadline_ - now);
    constexpr milliseconds max_timeout(std::numeric_limits<int>::max());
    return static_cast<int>(std::clamp(remaining, 0ms, max_timeout).count());
}

std::optional<IdleInterval> IdleTracker::observe(bool empty, Timestamp at, Clock::time_point now)
{
    if (state_ == State::Inactive && empty) {
        start_ = at;
        deadline_ = now + threshold_;
        state_ = State::Pending;
    }
    // A return or shutdown can arrive at the deadline before the timer wakes us.
    if (state_ == State::Pending && now >= deadline_) {
        state_ = State::Idle;
    }
    if (!empty) {
        const bool confirmed = state_ == State::Idle;
        state_ = State::Inactive;
        if (confirmed) {
            return IdleInterval { start_, at };
        }
    }
    return std::nullopt;
}
