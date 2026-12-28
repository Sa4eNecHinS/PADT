#include "storage/sqlite_storage.hpp"
#include "storage/interval.hpp"

#include <stdexcept>
#include <string_view>

namespace {

constexpr char schema[] = R"(
    CREATE TABLE IF NOT EXISTS intervals (
        event_id TEXT PRIMARY KEY NOT NULL,
        kind TEXT NOT NULL CHECK (kind IN ('activity', 'idle')),
        start_time INTEGER NOT NULL,
        end_time INTEGER NOT NULL,
        app TEXT, sub_app TEXT, title TEXT, cwd TEXT, url TEXT,
        tmux_session TEXT, tmux_pane TEXT
    )
)";

constexpr char insert_sql[] = R"(
    INSERT INTO intervals (event_id, kind, start_time, end_time, app, sub_app,
                           title, cwd, url, tmux_session, tmux_pane)
    VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    ON CONFLICT(event_id) DO NOTHING
)";

}

SQLiteStorage::SQLiteStorage(const std::filesystem::path& path)
{
    if (path.empty()) {
        throw std::runtime_error("Set XDG_DATA_HOME or HOME for SQLite");
    }
    std::filesystem::create_directories(path.parent_path());
    sqlite3* db = nullptr;
    const int result = sqlite3_open_v2(path.c_str(), &db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    db_.reset(db);
    check(result);
    if (sqlite3_db_readonly(db, "main") != 0) {
        throw std::runtime_error("Database is read-only");
    }

    // Setting journal_mode can succeed but return the old mode.
    bool wal = false;
    check(sqlite3_exec(db, "PRAGMA journal_mode=WAL", [](void* data, int, char** row, char**) {
        *static_cast<bool*>(data) = row[0] && std::string_view(row[0]) == "wal";
        return 0;
    }, &wal, nullptr));
    if (!wal) {
        throw std::runtime_error("Cannot enable WAL");
    }
    execute("PRAGMA synchronous=FULL");
    execute(schema);
    sqlite3_stmt* statement = nullptr;
    check(sqlite3_prepare_v2(db, insert_sql, -1, &statement, nullptr));
    insert_.reset(statement);
}

void SQLiteStorage::check(int result) const
{
    if (result != SQLITE_OK) {
        throw std::runtime_error(sqlite3_errmsg(db_.get()));
    }
}

void SQLiteStorage::execute(const char* sql)
{
    check(sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr));
}

bool SQLiteStorage::moved() const
{
    // A WAL connection can keep writing to an unlinked file after a path change.
    int moved = 0;
    const int result = sqlite3_file_control(db_.get(), "main", SQLITE_FCNTL_HAS_MOVED, &moved);
    return result == SQLITE_OK && moved != 0;
}

void SQLiteStorage::begin_replay()
{
    // Also verify that we can acquire the writer lock before declaring recovery.
    execute("BEGIN IMMEDIATE");
}

void SQLiteStorage::commit_replay()
{
    execute("COMMIT");
}

bool SQLiteStorage::insert(const StoredInterval& interval)
{
    auto* statement = insert_.get();
    auto text = [&](int index, const std::string& value) {
        check(sqlite3_bind_text64(statement, index, value.data(), value.size(), SQLITE_TRANSIENT, SQLITE_UTF8));
    };
    auto nullable = [&](int index, const std::optional<std::string>& value) {
        if (value) {
            text(index, *value);
        } else {
            check(sqlite3_bind_null(statement, index));
        }
    };
    text(1, interval.event_id);
    text(2, interval.kind);
    check(sqlite3_bind_int64(statement, 3, interval.start_time));
    check(sqlite3_bind_int64(statement, 4, interval.end_time));
    nullable(5, interval.app);
    nullable(6, interval.sub_app);
    nullable(7, interval.title);
    nullable(8, interval.cwd);
    nullable(9, interval.url);
    nullable(10, interval.tmux_session);
    nullable(11, interval.tmux_pane);
    if (sqlite3_step(statement) != SQLITE_DONE) {
        throw std::runtime_error(sqlite3_errmsg(db_.get()));
    }
    check(sqlite3_reset(statement));
    return sqlite3_changes(db_.get()) != 0;
}
