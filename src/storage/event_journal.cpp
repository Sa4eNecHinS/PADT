#include "storage/event_journal.hpp"
#include "storage/interval.hpp"

#include <cerrno>
#include <chrono>
#include <ctime>
#include <fcntl.h>
#include <fnmatch.h>
#include <fstream>
#include <iostream>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <sys/stat.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <uuid/uuid.h>

namespace {

namespace fs = std::filesystem;
using nlohmann::json;

json nullable(const std::optional<std::string>& value)
{
    return value ? json(*value) : json(nullptr);
}

std::string encode(const StoredInterval& event)
{
    const json record {
        { "event_id", event.event_id }, { "kind", event.kind },
        { "start_time", event.start_time }, { "end_time", event.end_time },
        { "app", nullable(event.app) }, { "sub_app", nullable(event.sub_app) },
        { "title", nullable(event.title) }, { "cwd", nullable(event.cwd) },
        { "url", nullable(event.url) }, { "tmux_session", nullable(event.tmux_session) },
        { "tmux_pane", nullable(event.tmux_pane) }
    };
    return record.dump() + '\n';
}

std::optional<StoredInterval> decode(const std::string& line)
{
    try {
        const auto record = json::parse(line);
        const auto id = record.at("event_id").get<std::string>();
        const auto kind = record.at("kind").get<std::string>();
        uuid_t uuid;
        auto timestamp = [](const json& field) {
            return field.is_number_integer() && (!field.is_number_unsigned()
                || field.get<std::uint64_t>() <= std::numeric_limits<std::int64_t>::max());
        };
        if (id.size() != 36 || uuid_parse(id.c_str(), uuid) != 0 || uuid_type(uuid) != 4
            || uuid_variant(uuid) != UUID_VARIANT_DCE || (kind != "activity" && kind != "idle")
            || !timestamp(record.at("start_time")) || !timestamp(record.at("end_time"))) {
            return std::nullopt;
        }
        auto text = [&](const char* name) -> std::optional<std::string> {
            const auto& field = record.at(name);
            if (field.is_null()) {
                return std::nullopt;
            }
            return field.get<std::string>();
        };
        return StoredInterval { id, kind, record.at("start_time").get<std::int64_t>(),
            record.at("end_time").get<std::int64_t>(), text("app"), text("sub_app"),
            text("title"), text("cwd"), text("url"), text("tmux_session"), text("tmux_pane") };
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

fs::path daily_path(const fs::path& directory, std::time_t when)
{
    if (directory.empty()) {
        throw std::runtime_error("Set HOME for the event journal");
    }
    std::tm local {};
    char name[32];
    if (!::localtime_r(&when, &local) || !std::strftime(name, sizeof(name), "%Y-%m-%d.jsonl", &local)) {
        throw std::runtime_error("Cannot determine journal date");
    }
    fs::create_directories(directory);
    return directory / name;
}

struct File {
    int fd;
    ~File() { ::close(fd); }
};

void append_line(const fs::path& path, std::string line)
{
    File file { ::open(path.c_str(), O_CREAT | O_RDWR | O_APPEND | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600) };
    if (file.fd == -1) {
        throw std::system_error(errno, std::generic_category(), "open " + path.string());
    }
    struct stat info {};
    if (::fstat(file.fd, &info) == -1 || !S_ISREG(info.st_mode)) {
        throw std::runtime_error("Not a regular journal file: " + path.string());
    }
    if (line.empty()) {
        return; // Availability probe only.
    }
    if (info.st_size > 0) {
        // Never overwrite history. Isolate a torn tail from the next record.
        char last;
        if (::pread(file.fd, &last, 1, info.st_size - 1) != 1) {
            throw std::runtime_error("Cannot read end of " + path.string());
        }
        if (last != '\n') {
            line.insert(line.begin(), '\n');
        }
    }
    std::size_t written = 0;
    while (written < line.size()) {
        const auto n = ::write(file.fd, line.data() + written, line.size() - written);
        if (n == -1 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            throw std::system_error(n < 0 ? errno : EIO, std::generic_category(), "write " + path.string());
        }
        written += n;
    }
    if (::fsync(file.fd) == -1) {
        throw std::system_error(errno, std::generic_category(), "sync " + path.string());
    }
    if (info.st_size == 0) {
        File directory { ::open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC) };
        if (directory.fd == -1 || ::fsync(directory.fd) == -1) {
            throw std::system_error(errno, std::generic_category(), "sync journal directory");
        }
    }
}

}

EventJournal::EventJournal(fs::path directory)
    : directory_(std::move(directory))
{
}

void EventJournal::probe() const
{
    append_line(daily_path(directory_, std::time(nullptr)), {});
}

void EventJournal::append(const StoredInterval& interval) const
{
    using namespace std::chrono;
    const auto end = floor<seconds>(milliseconds(interval.end_time));
    append_line(daily_path(directory_, end.count()), encode(interval));
}

bool EventJournal::replay(const std::function<void(const StoredInterval&)>& consume) const
{
    if (directory_.empty()) {
        return false;
    }
    bool complete = true;
    std::error_code error;
    for (fs::directory_iterator it(directory_, error), end; !error && it != end; it.increment(error)) {
        const auto& path = it->path();
        if (::fnmatch("[0-9][0-9][0-9][0-9]-[0-9][0-9]-[0-9][0-9].jsonl", path.filename().c_str(), 0) != 0) {
            continue;
        }
        std::error_code status_error;
        if (!fs::is_regular_file(it->symlink_status(status_error))) {
            std::cerr << "[journal] cannot read " << path << '\n';
            complete = false;
            continue;
        }
        std::ifstream input(path);
        std::string line;
        std::size_t number = 0;
        while (std::getline(input, line)) {
            ++number;
            if (const auto event = decode(line)) {
                consume(*event);
            } else {
                std::cerr << "[journal] skipping invalid record " << path << ':' << number << '\n';
            }
        }
        if (input.bad() || !input.eof()) {
            std::cerr << "[journal] read failed: " << path << '\n';
            complete = false;
        }
    }
    if (error) {
        std::cerr << "[journal] cannot list " << directory_ << ": " << error.message() << '\n';
    }
    return complete && !error;
}
