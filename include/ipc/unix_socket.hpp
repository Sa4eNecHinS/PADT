#pragma once

#include <cerrno>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

// SIGKILL leaves the filesystem socket behind. Only reclaim our own stale
// socket, not a live listener, a symlink, or an unrelated file at the path.
inline bool remove_stale_socket(const sockaddr_un& addr)
{
    struct stat before {}, after {};
    if (::lstat(addr.sun_path, &before) != 0 || !S_ISSOCK(before.st_mode)
        || before.st_uid != ::getuid()) {
        return false;
    }
    const int probe = ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (probe == -1) {
        return false;
    }
    const bool refused = ::connect(probe, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == -1
        && errno == ECONNREFUSED;
    ::close(probe);
    return refused && ::lstat(addr.sun_path, &after) == 0
        && before.st_dev == after.st_dev && before.st_ino == after.st_ino
        && ::unlink(addr.sun_path) == 0;
}
