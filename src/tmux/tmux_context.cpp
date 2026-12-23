#include "tmux/tmux_context.hpp"
#include "tmux/tmux_event.hpp"
#include "wm/desktop_state.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace {

constexpr char format[] = "#{client_pid}\t#{client_tty}\t#{client_flags}\t#{session_name}\t"
                          "#{pane_id}\t#{pane_current_command}\t#{pane_current_path}";

bool has_ancestor(pid_t client, pid_t window)
{
    // The client (not the tmux server or pane shell) descends from the terminal.
    // Bound the walk in case processes exit or are reparented while reading.
    for (int depth = 0; client > 1 && depth < 128; ++depth) {
        std::ifstream status("/proc/" + std::to_string(client) + "/status");
        std::string line;
        pid_t parent = 0;
        while (std::getline(status, line)) {
            if (line.starts_with("PPid:")) {
                std::istringstream(line.substr(5)) >> parent;
                break;
            }
        }
        if (parent == window) {
            return true;
        }
        client = parent;
    }
    return false;
}

std::optional<TmuxContext> parse_clients(const std::string& output,
    pid_t window_pid, const std::string& window_address)
{
    std::istringstream clients(output);
    std::optional<TmuxContext> active;
    std::string line;
    while (std::getline(clients, line)) {
        std::istringstream fields(line);
        std::string flags;
        TmuxContext context;
        if (!(fields >> context.client_pid) || fields.get() != '\t'
            || !std::getline(fields, context.client_tty, '\t')
            || !std::getline(fields, flags, '\t')
            || ("," + flags + ",").find(",focused,") == std::string::npos
            || !has_ancestor(context.client_pid, window_pid)) {
            continue;
        }
        // Never break a tie by activity or client order, even for a shared pane.
        if (active || context.client_tty.empty()
            || !std::getline(fields, context.session, '\t')
            || !std::getline(fields, context.pane_id, '\t')
            || !std::getline(fields, context.command, '\t')
            || !std::getline(fields, context.cwd)
            || context.session.empty() || !context.pane_id.starts_with('%')) {
            return std::nullopt;
        }
        context.window_pid = window_pid;
        context.window_address = window_address;
        active = std::move(context);
    }
    return active;
}

}

TmuxContextReader::~TmuxContextReader()
{
    if (child_ != -1) {
        finish_query(true);
    }
}

bool TmuxContextReader::pending() const noexcept
{
    return generation_ != query_generation_ || child_ != -1
        || deadline_ != Clock::time_point::max() || focus_deadline_.has_value();
}

int TmuxContextReader::poll_timeout() const
{
    if (child_ == -1 && generation_ != query_generation_) {
        return 0;
    }
    const auto wakeup = deadline_ == Clock::time_point::max() && focus_deadline_
        ? *focus_deadline_ : deadline_;
    if (wakeup == Clock::time_point::max()) {
        return -1;
    }
    const auto remaining = wakeup - Clock::now();
    if (remaining <= Clock::duration::zero()) {
        return 0;
    }
    // EOF can precede child exit. Don't block the compositor waiting for it.
    if (child_ != -1 && fd_ == -1) {
        return 10;
    }
    return static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(remaining).count());
}

bool TmuxContextReader::start_query()
{
    int pipe[2];
    if (::pipe2(pipe, O_CLOEXEC) == -1) {
        std::perror("tmux pipe");
        return false;
    }
    child_ = ::fork();
    if (child_ == 0) {
        ::close(pipe[0]);
        if (::dup2(pipe[1], STDOUT_FILENO) == -1) {
            ::_exit(127);
        }
        ::close(pipe[1]);
        ::execlp("tmux", "tmux", "list-clients", "-F", format, nullptr);
        ::_exit(127);
    }
    if (child_ == -1) {
        std::perror("tmux fork");
        ::close(pipe[0]);
        ::close(pipe[1]);
        return false;
    }
    ::close(pipe[1]);
    fd_ = pipe[0];
    output_.clear();
    deadline_ = Clock::now() + std::chrono::seconds(3);
    return true;
}

bool TmuxContextReader::finish_query(bool cancel)
{
    if (fd_ != -1) {
        ::close(fd_);
        fd_ = -1;
    }
    if (cancel) {
        ::kill(child_, SIGKILL);
    }
    int status;
    pid_t pid;
    do {
        pid = ::waitpid(child_, &status, cancel ? 0 : WNOHANG);
    } while (pid == -1 && errno == EINTR);
    if (pid == 0) {
        return false;
    }
    child_ = -1;
    return !cancel && pid > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool TmuxContextReader::set_desktop(const std::optional<DesktopState>& desktop)
{
    const pid_t pid = desktop ? desktop->pid.value_or(0) : 0;
    const auto address = desktop ? desktop->address.value_or("") : "";
    ++generation_;
    // The WM and terminal report focus independently. Allow a late focus hook
    // to resolve the new window before committing a desktop-only interval.
    focus_deadline_ = Clock::now() + std::chrono::milliseconds(500);
    if (pid == window_pid_ && address == window_address_) {
        return false;
    }
    // The compositor can switch addresses before the old PTY reports focus-out.
    previous_client_pid_ = pid == window_pid_ && context_ ? context_->client_pid : 0;
    window_pid_ = pid;
    window_address_ = address;
    launch_retries_.clear();
    const bool changed = context_.has_value();
    context_.reset();
    if (child_ != -1) {
        finish_query(true);
    }
    deadline_ = Clock::time_point::max();
    return changed;
}

void TmuxContextReader::notify(const TmuxEvent& event)
{
    // Coalesce bursts, but don't lose a change arriving during a query.
    ++generation_;
    if (event.kind == TmuxEvent::Kind::preexec) {
        launch_retries_[event.pane_id] = 0;
    } else if (event.kind == TmuxEvent::Kind::precmd) {
        launch_retries_.erase(event.pane_id);
    }
}

void TmuxContextReader::schedule_launch_retry()
{
    // preexec precedes exec; later shell hooks can keep zsh in the foreground.
    // Only the active pane matters. Never follow a background shell into focus.
    std::erase_if(launch_retries_, [this](const auto& entry) {
        return !context_ || context_->command != "zsh"
            || entry.first != context_->pane_id || entry.second >= 2;
    });
    if (launch_retries_.empty()) {
        return;
    }
    auto& retries = launch_retries_.begin()->second;
    deadline_ = Clock::now() + std::chrono::milliseconds(retries == 0 ? 50 : 125);
    ++retries;
}

bool TmuxContextReader::process(short revents)
{
    if (focus_deadline_ && Clock::now() >= *focus_deadline_) {
        // Expiry settles an unavailable result; it never starts another query.
        focus_deadline_.reset();
    }
    bool changed = false;
    if (child_ != -1) {
        const bool expired = Clock::now() >= deadline_;
        bool cancel = expired;
        if (fd_ != -1 && !expired) {
            if (!revents) {
                return false;
            }
            char buffer[4096];
            const auto n = ::read(fd_, buffer, sizeof(buffer));
            if (n > 0) {
                output_.append(buffer, static_cast<std::size_t>(n));
                return false;
            }
            if (n < 0 && errno == EINTR) {
                return false;
            }
            cancel = n < 0;
        }
        const bool success = finish_query(cancel);
        if (child_ != -1) {
            return false;
        }
        deadline_ = Clock::time_point::max();
        // A notification may have arrived after list-clients took its snapshot.
        if (query_generation_ == generation_) {
            if (!success) {
                std::cerr << "[tmux] context query " << (expired ? "timed out" : "failed") << '\n';
            }
            auto next = success ? parse_clients(output_, window_pid_, window_address_) : std::nullopt;
            if (next && next->client_pid == previous_client_pid_) {
                next.reset();
            } else if (next) {
                previous_client_pid_ = 0;
            }
            changed = context_ != next;
            context_ = std::move(next);
            if (context_ || !success || output_.empty()) {
                focus_deadline_.reset();
            }
            schedule_launch_retry();
        }
    }
    if (query_generation_ != generation_ || Clock::now() >= deadline_) {
        query_generation_ = generation_;
        if (window_pid_ <= 1 || window_address_.empty()) {
            launch_retries_.clear();
            focus_deadline_.reset();
            return changed;
        }
        if (!start_query()) {
            deadline_ = Clock::time_point::max();
            focus_deadline_.reset();
            launch_retries_.clear();
            context_.reset();
            return true;
        }
    }
    return changed;
}
