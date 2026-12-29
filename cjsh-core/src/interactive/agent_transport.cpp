/*
  agent_transport.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2026 Caden Finley

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in all
  copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
*/

#include "agent_transport.h"

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#ifdef __APPLE__
#include <sys/spawn.h>
#else
#include <dirent.h>
#endif

#include "cjsh_filesystem.h"
#include "shell_env.h"
#include "signal_handler.h"

#if !defined(__GLIBC__) || !defined(_GNU_SOURCE)
extern "C" char** environ;
#endif

namespace agent_session {
namespace {
using Clock = std::chrono::steady_clock;
using cjsh_filesystem::safe_close;

// The main thread changes this list. A child of fork reads it without a lock or an allocation.
std::vector<std::pair<const Transport*, std::array<int, 5>>> private_fds;

struct Pipe {
    int fds[2]{-1, -1};

    bool open() {
        int pair[2];
        if (cjsh_filesystem::create_pipe_cloexec(pair).is_error()) {
            return false;
        }
        for (size_t i = 0; i < 2; ++i) {
            fds[i] = cjsh_filesystem::dup_cloexec(pair[i], 32);
        }
        cjsh_filesystem::close_pipe(pair);
        return fds[0] >= 0 && fds[1] >= 0;
    }

    ~Pipe() {
        cjsh_filesystem::close_pipe(fds);
    }
};

bool nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool isolate(posix_spawn_file_actions_t& actions, short& flags) {
#ifdef POSIX_SPAWN_CLOEXEC_DEFAULT
    (void)actions;
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
    return true;
#else
    (void)flags;
    DIR* descriptors = opendir("/dev/fd");
    if (!descriptors) {
        descriptors = opendir("/proc/self/fd");
    }
    if (!descriptors) {
        return false;
    }
    bool ok = true;
    while (const auto* entry = readdir(descriptors)) {
        const long fd = std::strtol(entry->d_name, nullptr, 10);
        if (fd > STDERR_FILENO && fd != dirfd(descriptors) &&
            posix_spawn_file_actions_addclose(&actions, static_cast<int>(fd)) != 0) {
            ok = false;
            break;
        }
    }
    (void)closedir(descriptors);
    return ok;
#endif
}

pid_t launch(const std::vector<std::string>& command, int input, int output, int errors) {
    auto args = cjsh_env::build_exec_argv(command);
    posix_spawnattr_t attributes;
    posix_spawn_file_actions_t actions;
    if (posix_spawnattr_init(&attributes) != 0) {
        return -1;
    }
    if (posix_spawn_file_actions_init(&actions) != 0) {
        (void)posix_spawnattr_destroy(&attributes);
        return -1;
    }
    sigset_t mask;
    sigset_t defaults;
    (void)sigemptyset(&mask);
    (void)sigfillset(&defaults);
    short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP;
    pid_t pid = -1;
    if (posix_spawn_file_actions_adddup2(&actions, input, STDIN_FILENO) != 0 ||
        posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO) != 0 ||
        posix_spawn_file_actions_adddup2(&actions, errors, STDERR_FILENO) != 0 ||
        !isolate(actions, flags) || posix_spawnattr_setpgroup(&attributes, 0) != 0 ||
        posix_spawnattr_setsigmask(&attributes, &mask) != 0 ||
        posix_spawnattr_setsigdefault(&attributes, &defaults) != 0 ||
        posix_spawnattr_setflags(&attributes, flags) != 0 ||
        posix_spawnp(&pid, args.front(), &actions, &attributes, args.data(), environ) != 0) {
        pid = -1;
    }
    (void)posix_spawn_file_actions_destroy(&actions);
    (void)posix_spawnattr_destroy(&attributes);
    return pid;
}
}  // namespace

// A subshell can run builtins after fork without an exec.
void Transport::close_in_subshell() {
    for (auto& entry : private_fds) {
        for (int& fd : entry.second) {
            if (fd >= 0) {
                (void)close(fd);
                fd = -1;
            }
        }
    }
}

bool Transport::start(const std::vector<std::string>& command, Receiver receive) {
    if (command.empty() || command.front().empty() || !receive || pid_ >= 0) {
        return false;
    }
    static const int registered = pthread_atfork(nullptr, nullptr, close_in_subshell);
    Pipe in, out, err, wakeup;
    if (registered != 0 || !in.open() || !out.open() || !err.open() || !wakeup.open() ||
        !nonblocking(in.fds[1]) || !nonblocking(out.fds[0]) || !nonblocking(err.fds[0]) ||
        !nonblocking(wakeup.fds[0]) || !nonblocking(wakeup.fds[1])) {
        return false;
    }
    pid_ = launch(command, in.fds[0], out.fds[1], err.fds[1]);
    if (pid_ < 0) {
        return false;
    }
    input_ = std::exchange(in.fds[1], -1);
    output_ = std::exchange(out.fds[0], -1);
    errors_ = std::exchange(err.fds[0], -1);
    wake_pipe_[0] = std::exchange(wakeup.fds[0], -1);
    wake_pipe_[1] = std::exchange(wakeup.fds[1], -1);
    private_fds.push_back({this, {input_, output_, errors_, wake_pipe_[0], wake_pipe_[1]}});
    stopping_ = false;
    try {
        worker_ = with_signals_blocked(
            [&] { return std::thread(&Transport::run, this, std::move(receive)); });
    } catch (...) {
        stop();
        return false;
    }
    return true;
}

void Transport::wake() const {
    while (write(wake_pipe_[1], "w", 1) == -1 && errno == EINTR) {
    }
}

bool Transport::send(const std::string& frame) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_ || frame.size() + pending_.size() >= max_frame) {
        return false;
    }
    pending_ += frame;
    pending_ += '\n';
    wake();
    return true;
}

// Only the worker reads or writes the child pipes. It never waits for the editor.
void Transport::run(const Receiver& receive) {
    std::string incoming, outgoing;
    size_t written = 0;
    int output = output_;
    int errors = errors_;
    auto deadline = Clock::time_point::max();
    char buffer[16384];
    while (true) {
        if (stopping_ && input_ >= 0) {
            safe_close(std::exchange(input_, -1));
            deadline = Clock::now() + std::chrono::milliseconds(500);
        }
        if (written == outgoing.size()) {
            std::lock_guard<std::mutex> lock(mutex_);
            outgoing.clear();
            outgoing.swap(pending_);
            written = 0;
        }
        const int timeout =
            input_ >= 0 ? -1
                        : static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                               deadline - Clock::now())
                                               .count());
        if (input_ < 0 && (timeout <= 0 || (output < 0 && errors < 0))) {
            return;
        }
        pollfd fds[] = {{wake_pipe_[0], POLLIN, 0},
                        {output, POLLIN, 0},
                        {errors, POLLIN, 0},
                        {outgoing.empty() ? -1 : input_, POLLOUT, 0}};
        if (poll(fds, 4, timeout) < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (fds[0].revents) {
            const auto n = read(wake_pipe_[0], buffer, sizeof(buffer));
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                break;
            }
            if (stopping_) {
                continue;
            }
        }
        if (fds[2].revents) {
            // Discard diagnostics. They can contain tokens and never enter the transcript.
            const auto n = read(errors, buffer, sizeof(buffer));
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                errors = -1;
            }
        }
        if (fds[1].revents) {
            const auto n = read(output, buffer, sizeof(buffer));
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) {
                output = -1;
                if (!stopping_) {
                    break;
                }
            } else if (n > 0 && !stopping_) {
                std::string_view bytes(buffer, static_cast<size_t>(n));
                while (!bytes.empty() && !stopping_) {
                    const size_t newline = bytes.find('\n');
                    incoming.append(bytes.substr(0, newline));
                    if (incoming.size() > max_frame) {
                        (void)receive({});
                        return;
                    }
                    if (newline == std::string_view::npos) {
                        break;
                    }
                    if (!incoming.empty() && !receive(incoming)) {
                        return;
                    }
                    incoming.clear();
                    bytes.remove_prefix(newline + 1);
                }
            }
        }
        if (fds[3].revents && !stopping_) {
            const auto n = write(input_, outgoing.data() + written, outgoing.size() - written);
            if (n > 0) {
                written += static_cast<size_t>(n);
            } else if (n < 0 && errno != EAGAIN && errno != EINTR) {
                break;
            }
        }
    }
    if (!stopping_) {
        (void)receive({});
    }
}

void Transport::terminate_group(bool force) const {
    if (pid_ <= 0) {
        return;
    }
    // Keep the leader waitable until its helpers release the protocol pipes.
    siginfo_t ended{};
    int result;
    do {
        result = waitid(P_PID, static_cast<id_t>(pid_), &ended, WEXITED | WNOHANG | WNOWAIT);
    } while (result < 0 && errno == EINTR);
    if (result == 0 && (force || ended.si_pid == pid_)) {
        (void)kill(-pid_, SIGKILL);
    }
}

void Transport::stop() {
    if (pid_ < 0) {
        return;
    }
    stopping_ = true;
    wake();
    if (worker_.joinable()) {
        worker_.join();
    }
    private_fds.erase(std::remove_if(private_fds.begin(), private_fds.end(),
                                     [this](const auto& entry) { return entry.first == this; }),
                      private_fds.end());
    safe_close(std::exchange(input_, -1));
    safe_close(std::exchange(output_, -1));
    safe_close(std::exchange(errors_, -1));
    cjsh_filesystem::close_pipe(wake_pipe_);
    pending_.clear();
    terminate_group(true);
    while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {
    }
    pid_ = -1;
}

}  // namespace agent_session
