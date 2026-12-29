#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/un.h>
#include <sys/socket.h>

namespace browser_ipc {

inline constexpr std::uint32_t max_message_size = 1024 * 1024;

inline bool socket_address(sockaddr_un& addr)
{
    const char* dir = std::getenv("XDG_RUNTIME_DIR");
    if (!dir || dir[0] != '/') {
        return false;
    }
    const auto path = std::string(dir) + "/padt-browser.sock";
    if (path.size() >= sizeof(addr.sun_path)) {
        return false;
    }
    addr = {};
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
    return true;
}

}
