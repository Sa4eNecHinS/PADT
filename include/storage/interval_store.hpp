#pragma once

#include "storage/event_journal.hpp"
#include "storage/sqlite_storage.hpp"

#include <chrono>
#include <optional>

struct Activity;
struct IdleInterval;

class IntervalStore {
public:
    // Throws on critical failure only: neither backend can accept intervals.
    IntervalStore();
    void save(const Activity& activity);
    void save(const IdleInterval& idle);

    // No wakeups while healthy. Retry even when no new intervals complete.
    int poll_timeout() const;
    void retry();

private:
    using Clock = std::chrono::steady_clock;
    EventJournal journal_;
    std::optional<SQLiteStorage> database_;
    bool journal_available_ = true;
    bool sqlite_available_ = true;
    bool replay_pending_ = false;
    Clock::time_point retry_at_ = Clock::time_point::max();

    void persist(const StoredInterval* interval);
    void replay();
};
