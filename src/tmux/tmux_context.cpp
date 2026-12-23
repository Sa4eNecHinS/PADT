#include "tmux/tmux_context.hpp"
#include "tmux/tmux_event.hpp"

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <fcntl.h>
#include <iostream>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace {

// A daemon has no target pane. display-message may select a detached session
// (or the pane PADT started in), so only consider attached clients.
constexpr char format[] = "#{client_activity}\t#{client_flags}\t#{session_name}\t"
                          "#{pane_id}\t#{pane_current_command}\t#{pane_current_path}";

std::optional<TmuxContext> parse_clients(const std::string& output)
{
    std::istringstream clients(output);
    std::optional<TmuxContext> active;
    std::pair<bool, long long> best {};
    std::string line;
    while (std::getline(clients, line)) {
        std::istringstream fields(line);
        long long activity;
        std::string flags;
        TmuxContext context;
        if (!(fields >> activity) || fields.get() != '\t'
            || !std::getline(fields, flags, '\t')
            || !std::getline(fields, context.session, '\t')
            || !std::getline(fields, context.pane_id, '\t')
            || !std::getline(fields, context.command, '\t')
            || !std::getline(fields, context.cwd)
            || context.session.empty() || !context.pane_id.starts_with('%')) {
            continue;
        }
        const std::pair rank { flags.find("focused") != std::string::npos, activity };
        if (!active || rank > best) {
            best = rank;
            active = std::move(context);
        }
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

int TmuxContextReader::poll_timeout() const
{
    if (deadline_ == Clock::time_point::max()) {
        return -1;
    }
    const auto remaining = deadline_ - Clock::now();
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

void TmuxContextReader::notify(const TmuxEvent& event)
{
    // Coalesce bursts, but don't lose a change arriving during a query.
    pending_ = true;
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
        if (!success) {
            std::cerr << "[tmux] context query " << (expired ? "timed out" : "failed") << '\n';
        }
        auto next = success ? parse_clients(output_) : std::nullopt;
        changed = context_ != next;
        context_ = std::move(next);
        deadline_ = Clock::time_point::max();
        if (!pending_) {
            schedule_launch_retry();
        }
    }
    if (pending_ || Clock::now() >= deadline_) {
        pending_ = false;
        if (!start_query()) {
            deadline_ = Clock::time_point::max();
            launch_retries_.clear();
            context_.reset();
            return true;
        }
    }
    return changed;
}
