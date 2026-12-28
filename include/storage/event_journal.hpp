#pragma once

#include <filesystem>
#include <functional>

struct StoredInterval;

class EventJournal {
public:
    explicit EventJournal(std::filesystem::path directory);
    void probe() const;
    void append(const StoredInterval& interval) const;
    // False means some files could not be read. Consumer errors propagate.
    bool replay(const std::function<void(const StoredInterval&)>& consume) const;

private:
    std::filesystem::path directory_;
};
