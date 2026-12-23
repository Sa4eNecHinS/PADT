#pragma once

#include <poll.h>

#include <map>
#include <string>
#include <vector>

struct TmuxEvent {
    enum class Kind { changed, preexec, precmd, chpwd };

    Kind kind;
    std::string pane_id; // Empty for server-wide tmux-changed notifications.
};

class TmuxEventReader {
private:
    int listen_fd_ = -1;
    std::string socket_path_;
    std::map<int, std::string> clients_;

public:
    explicit TmuxEventReader(std::string socket_path);
    ~TmuxEventReader();

    TmuxEventReader(const TmuxEventReader&) = delete;
    TmuxEventReader& operator=(const TmuxEventReader&) = delete;

    void accept_available();
    void append_client_fds(std::vector<pollfd>& fds) const;
    std::vector<TmuxEvent> read_client(const pollfd& client);

    int fd() const noexcept { return listen_fd_; }
};
