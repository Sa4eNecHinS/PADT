#include "storage/interval_store.hpp"
#include "activity/activity.hpp"
#include "activity/idle_tracker.hpp"
#include "notification.hpp"
#include "storage/interval.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <uuid/uuid.h>

namespace {

namespace fs = std::filesystem;

fs::path home_data(const char* suffix)
{
    const char* home = std::getenv("HOME");
    if (!home || !fs::path(home).is_absolute()) {
        return {};
    }
    return fs::path(home) / ".local/share/padt" / suffix;
}

fs::path database_path()
{
    const char* data = std::getenv("XDG_DATA_HOME");
    if (data && fs::path(data).is_absolute()) {
        return fs::path(data) / "padt/padt.db";
    }
    return home_data("padt.db");
}

std::string event_id()
{
    uuid_t id;
    uuid_generate_random(id);
    char text[37];
    uuid_unparse_lower(id, text);
    return text;
}

std::int64_t unix_ms(Timestamp time)
{
    return std::chrono::floor<std::chrono::milliseconds>(time.time_since_epoch()).count();
}

void transition(const std::string& name, bool& available, bool now_available)
{
    if (available == now_available) {
        return;
    }
    available = now_available;
    if (available) {
        std::cerr << "[storage] " << name << " recovered\n";
    } else {
        notify(NotificationLevel::Warning, name + " unavailable. Tracking continues with one backend.");
    }
}

}

IntervalStore::IntervalStore()
    : journal_(home_data("logs"))
{
    persist(nullptr);
}

void IntervalStore::save(const Activity& activity)
{
    const auto& context = activity.context;
    const StoredInterval event { event_id(), "activity", unix_ms(activity.start_time),
        unix_ms(activity.end_time), context.app, context.sub_app, context.title, context.cwd,
        std::nullopt, context.tmux_session, context.tmux_pane };
    persist(&event);
}

void IntervalStore::save(const IdleInterval& idle)
{
    StoredInterval event {};
    event.event_id = event_id();
    event.kind = "idle";
    event.start_time = unix_ms(idle.start_time);
    event.end_time = unix_ms(idle.end_time);
    persist(&event);
}

int IntervalStore::poll_timeout() const
{
    if (retry_at_ == Clock::time_point::max()) {
        return -1;
    }
    const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(retry_at_ - Clock::now());
    return remaining.count() > 0 ? static_cast<int>(remaining.count()) : 0;
}

void IntervalStore::retry()
{
    if (retry_at_ != Clock::time_point::max()) {
        persist(nullptr);
    }
}

void IntervalStore::replay()
{
    std::size_t restored = 0;
    database_->begin_replay();
    const bool complete = journal_.replay([&](const StoredInterval& event) {
        if (database_->insert(event)) {
            ++restored;
        }
    });
    database_->commit_replay();
    if (restored) {
        std::cerr << "[storage] recovered " << restored << " journal record(s)\n";
    } else if (complete && replay_pending_) {
        std::cerr << "[storage] journal replay complete\n";
    }
    replay_pending_ = !complete;
}

void IntervalStore::persist(const StoredInterval* interval)
{
    bool journal_ok = true;
    try {
        if (interval) {
            journal_.append(*interval);
        } else {
            journal_.probe();
        }
    } catch (const std::exception& e) {
        std::cerr << "[storage] journal failed: " << e.what() << '\n';
        journal_ok = false;
    }

    try {
        if (database_ && database_->moved()) {
            database_.reset();
        }
        const bool opening = !database_;
        if (opening) {
            database_.emplace(database_path());
        }
        // Save the live event independently, even if an old journal is unreadable.
        if (interval) {
            database_->insert(*interval);
        }
        // A read error in an old file must not cause a full scan on every write.
        const bool journal_recovered = journal_ok && !journal_available_;
        if (opening || journal_recovered || (!interval && journal_ok && replay_pending_)) {
            replay();
        }
    } catch (const std::exception& e) {
        std::cerr << "[storage] SQLite failed: " << e.what() << '\n';
        database_.reset(); // Also rolls back any unfinished replay transaction.
    }

    if (!journal_ok && !database_) {
        notify(NotificationLevel::SOS, "Journal and SQLite unavailable. Tracking stopped.");
        throw std::runtime_error("[storage] critical: neither backend is available");
    }
    transition("Journal", journal_available_, journal_ok);
    transition("SQLite", sqlite_available_, database_.has_value());
    if (journal_ok && database_ && !replay_pending_) {
        retry_at_ = Clock::time_point::max();
    } else if (!interval || retry_at_ == Clock::time_point::max()) {
        retry_at_ = Clock::now() + std::chrono::seconds(2);
    }
}
