#pragma once

#include <string>
#include <vector>

struct HyprEvent {
    std::string event_name;
    std::string event_description;
};

struct HyprReadResult {
    std::vector<HyprEvent> events;
    bool disconnected = false;
};

class HyprEventReader {
private:
    int socket_fd;
    std::string pending;

public:
    explicit HyprEventReader(int socket_fd);

    int fd() const noexcept { return socket_fd; };
    HyprReadResult read_available();
};
