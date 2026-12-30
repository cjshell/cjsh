/*
  zsh_multios.cpp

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

#include "zsh_multios.h"

#include <dirent.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <memory>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "cjsh_filesystem.h"
#include "numeric_utils.h"
#include "parser.h"
#include "shell.h"
#include "shell_dialect.h"
#include "signal_handler.h"

namespace {

// An inherited pipe writer can keep another stage from ever receiving EOF.
void close_unrelated(int pipe_fd, const std::vector<int>& files) {
    const auto close_one = [&](int fd) {
        if (fd != pipe_fd && std::find(files.begin(), files.end(), fd) == files.end()) {
            (void)close(fd);
        }
    };
    if (auto* directory = opendir("/dev/fd")) {
        while (const auto* entry = readdir(directory)) {
            int fd = -1;
            if (numeric_utils::parse_int_strict(entry->d_name, fd) && fd >= 0 &&
                fd != dirfd(directory)) {
                close_one(fd);
            }
        }
        (void)closedir(directory);
        return;
    }
    const long limit = sysconf(_SC_OPEN_MAX);
    for (int fd = 0; fd < limit; ++fd) {
        close_one(fd);
    }
}

bool copy_data(int input, const std::vector<int>& outputs) {
    std::array<char, 16384> bytes;
    for (;;) {
        const ssize_t count = read(input, bytes.data(), bytes.size());
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return count == 0;
        }
        const std::string_view text(bytes.data(), static_cast<size_t>(count));
        for (const int out : outputs) {
            if (cjsh_filesystem::write_all(out, text).is_error()) {
                return false;
            }
        }
    }
}

[[noreturn]] void relay_data(int channel, const std::vector<int>& files, bool input) {
    reset_child_signals();
    (void)signal(SIGPIPE, SIG_IGN);
    close_unrelated(channel, files);
    if (input) {
        const std::vector<int> destination{channel};
        for (const int file : files) {
            if (!copy_data(file, destination)) {
                _exit(1);
            }
        }
    } else if (!copy_data(channel, files)) {
        _exit(1);
    }
    _exit(0);
}

pid_t wait_for(pid_t pid, int& status, int options) {
    pid_t result;
    do {
        result = waitpid(pid, &status, options);
    } while (result < 0 && errno == EINTR);
    return result;
}

}  // namespace

std::unique_ptr<DialectRedirections> config::make_zsh_redirections(const Command& command) {
    if (command.redirection_order.empty() ||
        (command.redirection_order.size() == 1 && !command.pipeline_input &&
         !command.pipeline_output)) {
        return nullptr;
    }
    return std::make_unique<ZshMultios>(command);
}

ZshMultios::ZshMultios(const Command& command) {
    int highest = 9;
    for (const auto& redirect : command.redirection_order) {
        highest = std::max({highest, redirect.destination_fd(), redirect.target_fd});
    }
    first_copy = highest == std::numeric_limits<int>::max() ? highest : highest + 1;
    if (command.pipeline_input) {
        add(STDIN_FILENO, true);
    }
    if (command.pipeline_output) {
        add(STDOUT_FILENO, false);
    }
}

ZshMultios::~ZshMultios() {
    for (const auto& entry : groups) {
        for (const int fd : entry.second.files) {
            cjsh_filesystem::safe_close(fd);
        }
    }
}

std::optional<int> ZshMultios::add(int fd, bool input) {
    const auto [entry, first] = groups.try_emplace(fd, Group{input, {}});
    if (first) {
        return std::nullopt;
    }
    auto& group = entry->second;
    if (group.input != input) {
        return fd;
    }
    const int copy = cjsh_filesystem::dup_cloexec(fd, first_copy);
    if (copy < 0) {
        throw std::runtime_error(std::strerror(errno));
    }
    group.files.push_back(copy);
    return std::nullopt;
}

std::optional<int> ZshMultios::before(const CommandRedirection& redirection) {
    if (!first_copy) {
        return std::nullopt;
    }
    using Type = CommandRedirectionType;
    const int fd = redirection.destination_fd();
    switch (redirection.type) {
        case Type::Close:
            if (auto it = groups.find(fd); it != groups.end()) {
                for (const int file : it->second.files) {
                    cjsh_filesystem::safe_close(file);
                }
                (void)groups.erase(it);
            }
            return std::nullopt;
        case Type::Duplicate:
            // Duplication shares the destinations that exist at this point.
            if (auto it = groups.find(redirection.target_fd); it != groups.end()) {
                connect(it->first, it->second);
            }
            return add(fd, redirection.input_duplicate);
        case Type::Input:
        case Type::FdInput:
        case Type::HereDoc:
        case Type::HereString:
            return add(fd, true);
        case Type::BothOutput:
            if (auto conflict = add(STDERR_FILENO, false)) {
                return conflict;
            }
            break;
        default:
            break;
    }
    return add(fd, false);
}

void ZshMultios::connect(int fd, Group& group) {
    if (group.files.empty()) {
        return;
    }
    int ends[2];
    const auto pipe = cjsh_filesystem::create_pipe_cloexec(ends);
    if (pipe.is_error()) {
        throw std::runtime_error(pipe.error());
    }
    const auto pid = fork();
    if (pid < 0) {
        const int error = errno;
        cjsh_filesystem::close_pipe(ends);
        throw std::runtime_error(std::strerror(error));
    }
    if (pid == 0) {
        group.files.push_back(fd);
        relay_data(ends[group.input ? 1 : 0], group.files, group.input);
    }
    relays.push_back({pid, group.input});
    for (const int file : group.files) {
        cjsh_filesystem::safe_close(file);
    }
    group.files.clear();
    cjsh_filesystem::safe_close(ends[group.input ? 1 : 0]);
    const auto result = cjsh_filesystem::move_fd(ends[group.input ? 0 : 1], fd);
    if (result.is_error()) {
        throw std::runtime_error(result.error());
    }
}

void ZshMultios::connect() {
    for (auto& [fd, group] : groups) {
        connect(fd, group);
    }
}

void ZshMultios::wait(bool cancel) {
    for (const auto& relay : relays) {
        int status = 0;
        if (wait_for(relay.pid, status, WNOHANG) == 0) {
            // A command such as read can finish before the input reaches EOF.
            if (cancel || relay.input) {
                (void)kill(relay.pid, SIGTERM);
            }
            (void)wait_for(relay.pid, status, 0);
        }
    }
    relays.clear();
}

void ZshMultios::supervise_child() {
    if (relays.empty()) {
        return;
    }
    const auto pid = fork();
    if (pid == 0) {
        relays.clear();
        return;
    }
    if (pid < 0) {
        const int error = errno;
        wait(true);
        throw std::runtime_error(std::strerror(error));
    }
    close_unrelated(-1, {});
    int status = 0;
    const bool finished = wait_for(pid, status, 0) == pid;
    wait();
    if (finished && WIFSIGNALED(status)) {
        (void)signal(WTERMSIG(status), SIG_DFL);
        (void)raise(WTERMSIG(status));
    }
    _exit(finished && WIFEXITED(status) ? WEXITSTATUS(status) : 1);
}
