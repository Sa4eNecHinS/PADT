#pragma once

#include <filesystem>
#include <memory>
#include <sqlite3.h>

struct StoredInterval;

class SQLiteStorage {
public:
    explicit SQLiteStorage(const std::filesystem::path& path);
    bool moved() const;
    bool insert(const StoredInterval& interval);
    void begin_replay();
    void commit_replay();

private:
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db_ { nullptr, sqlite3_close };
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> insert_ { nullptr, sqlite3_finalize };

    void execute(const char* sql);
    void check(int result) const;
};
