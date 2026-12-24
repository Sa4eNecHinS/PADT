#include "idle_config.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
constexpr auto default_threshold = 5min;

fs::path config_path()
{
    const char* config = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    if (config && fs::path(config).is_absolute()) {
        return fs::path(config) / "padt/idle-threshold";
    }
    if (home && *home) {
        return fs::path(home) / ".config/padt/idle-threshold";
    }
    return { };
}

std::optional<std::chrono::seconds> parse_seconds(std::string_view text)
{
    int value = 0;
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, value);
    if (result.ec != std::errc { } || result.ptr != end || value <= 0) {
        return std::nullopt;
    }
    return std::chrono::seconds(value);
}

void save(const fs::path& path, std::chrono::seconds threshold)
{
    fs::create_directories(path.parent_path());
    auto temp = path.string() + ".XXXXXX";
    const auto text = std::to_string(threshold.count()) + '\n';
    const int fd = ::mkstemp(temp.data());
    if (fd == -1) {
        throw std::runtime_error("Cannot create idle threshold file in " + path.parent_path().string());
    }
    const auto written = ::write(fd, text.data(), text.size());
    if (::close(fd) != 0 || written != static_cast<ssize_t>(text.size())
        || ::rename(temp.c_str(), path.c_str()) != 0) {
        ::unlink(temp.c_str());
        throw std::runtime_error("Cannot save idle threshold to " + path.string());
    }
}

}

std::chrono::seconds idle_threshold(int argc, char* argv[])
{
    const auto path = config_path();
    if (argc == 1) {
        if (path.empty() || !fs::exists(path)) {
            return default_threshold;
        }
        std::ifstream input(path);
        std::string value, extra;
        if (input >> value && !(input >> extra) && input.eof()) {
            if (const auto saved = parse_seconds(value)) {
                return *saved;
            }
        }
        std::cerr << "[idle] invalid or unreadable " << path << "; using default\n";
        return default_threshold;
    }

    const bool reset = argc == 2 && std::string_view(argv[1]) == "--reset-idle-threshold";
    if (!reset && !(argc == 3 && std::string_view(argv[1]) == "--idle-threshold")) {
        throw std::invalid_argument("Usage: padt [--idle-threshold SECONDS | --reset-idle-threshold]");
    }
    if (path.empty()) {
        throw std::runtime_error("Set XDG_CONFIG_HOME or HOME to persist the idle threshold");
    }
    if (reset) {
        fs::remove(path);
        return default_threshold;
    }
    const auto threshold = parse_seconds(argv[2]);
    if (!threshold) {
        throw std::invalid_argument("Idle threshold must be a positive integer in seconds");
    }
    save(path, *threshold);
    return *threshold;
}
