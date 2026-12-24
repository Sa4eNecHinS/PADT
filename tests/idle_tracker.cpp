#include "activity/idle_tracker.hpp"

#include <source_location>
#include <stdexcept>

namespace {

using namespace std::chrono_literals;
using enum IdleTracker::State;

void check(bool condition, std::source_location source = std::source_location::current())
{
    if (!condition) {
        throw std::runtime_error("unexpected idle state at line " + std::to_string(source.line()));
    }
}

}

int main()
{
    const Timestamp wall {};
    const IdleTracker::Clock::time_point now {};
    IdleTracker tracker(5min);
    check(tracker.state() == Inactive && tracker.poll_timeout(now) == -1);
    check(!tracker.observe(false, wall, now));
    check(!tracker.observe(true, wall, now));
    check(tracker.state() == Pending && tracker.poll_timeout(now) == 300000);
    // Empty-to-empty and unrelated wakeups keep the original deadline.
    check(!tracker.observe(true, wall + 2min, now + 2min));
    check(tracker.poll_timeout(now + 2min) == 180000);
    check(tracker.poll_timeout(now + 5min - 1us) == 1);
    check(tracker.poll_timeout(now + 5min) == 0);
    check(!tracker.observe(true, wall + 5min, now + 5min));
    check(tracker.state() == Idle && tracker.poll_timeout(now + 5min) == -1);
    check(!tracker.observe(true, wall + 6min, now + 6min));
    auto interval = tracker.observe(false, wall + 7min, now + 7min);
    check(interval && interval->start_time == wall && interval->end_time == wall + 7min);
    check(tracker.state() == Inactive && !tracker.observe(false, wall + 7min, now + 7min));

    // A wall-clock jump must not qualify a short stay. The next stay starts fresh.
    check(!tracker.observe(true, wall + 8min, now + 8min));
    check(!tracker.observe(false, wall + 2h, now + 13min - 1ns));
    check(tracker.state() == Inactive && tracker.poll_timeout(now + 13min) == -1);
    check(!tracker.observe(true, wall + 3h, now + 14min));
    // Return or shutdown exactly at the deadline, without a prior timeout wakeup.
    interval = tracker.observe(false, wall + 3h + 5min, now + 19min);
    check(interval && interval->start_time == wall + 3h && interval->end_time == wall + 3h + 5min);
    check(!tracker.observe(false, wall + 4h, now + 20min));
}
