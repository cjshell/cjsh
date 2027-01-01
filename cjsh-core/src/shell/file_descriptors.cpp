/*
  file_descriptors.cpp

  This file is part of cjsh, CJ's Shell

  MIT License

  Copyright (c) 2027 Caden Finley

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

#include "cjsh_filesystem.h"

#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>

#include <algorithm>
#include <functional>
#include <string>
#include <system_error>
#include <vector>

#include "numeric_utils.h"

namespace cjsh_filesystem {

Result<void> move_fd(int fd, int target) {
    if (fd == target) {
        if (fcntl(fd, F_SETFD, 0) == -1) {
            return Result<void>::error("Failed to clear close-on-exec on file descriptor " +
                                       std::to_string(fd) + ": " +
                                       std::system_category().message(errno));
        }
        return Result<void>::ok();
    }
    auto result = safe_dup2(fd, target);
    safe_close(fd);
    return result;
}

Result<void> safe_dup2(int oldfd, int newfd) {
    if (::dup2(oldfd, newfd) == -1) {
        return Result<void>::error("Failed to duplicate file descriptor " + std::to_string(oldfd) +
                                   " to " + std::to_string(newfd) + ": " +
                                   std::system_category().message(errno));
    }
    return Result<void>::ok();
}

void safe_close(int fd) {
    if (fd >= 0) {
        (void)::close(fd);
    }
}

// preserve existing descriptor flags while preventing inheritance through exec.
// the descriptor remains usable by the shell and by forked children before exec.
Result<void> set_close_on_exec(int fd) {
    int flags = ::fcntl(fd, F_GETFD);
    if (flags == -1) {
        return Result<void>::error("failed to get file descriptor flags for fd " +
                                   std::to_string(fd) + ": " +
                                   std::system_category().message(errno));
    }

    if (::fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == -1) {
        return Result<void>::error("failed to set close-on-exec on fd " + std::to_string(fd) +
                                   ": " + std::system_category().message(errno));
    }

    return Result<void>::ok();
}

int dup_cloexec(int fd, int min_fd) {
#ifdef F_DUPFD_CLOEXEC
    // Older kernels can reject a command that the SDK defines.
    const int atomic_copy = ::fcntl(fd, F_DUPFD_CLOEXEC, min_fd);
    if (atomic_copy != -1 || errno != EINVAL) {
        return atomic_copy;
    }
#endif
    const int copy = ::fcntl(fd, F_DUPFD, min_fd);
    if (copy != -1 && ::fcntl(copy, F_SETFD, FD_CLOEXEC) == -1) {
        const int saved_errno = errno;
        safe_close(copy);
        errno = saved_errno;
        return -1;
    }
    return copy;
}

// retain ownership of both ends until both close-on-exec updates succeed. errors
// close the pair; only a successful return gives the caller live descriptors.
Result<void> create_pipe_cloexec(int pipe_fds[2]) {
    if (::pipe(pipe_fds) == -1) {
        return Result<void>::error("failed to create pipe: " +
                                   std::system_category().message(errno));
    }

    ScopedFd read_end(pipe_fds[0]);
    ScopedFd write_end(pipe_fds[1]);

    auto read_result = set_close_on_exec(read_end.get());
    if (read_result.is_error()) {
        return Result<void>::error("failed to secure pipe read end: " + read_result.error());
    }

    auto write_result = set_close_on_exec(write_end.get());
    if (write_result.is_error()) {
        return Result<void>::error("failed to secure pipe write end: " + write_result.error());
    }

    pipe_fds[0] = read_end.release();
    pipe_fds[1] = write_end.release();

    return Result<void>::ok();
}

void close_pipe(int pipe_fds[2]) {
    safe_close(pipe_fds[0]);
    safe_close(pipe_fds[1]);
    pipe_fds[0] = -1;
    pipe_fds[1] = -1;
}

thread_local PrivateFd* PrivateFd::active = nullptr;

// Keep stable addresses for tracing. A vector of backups can destroy its elements in either order.
PrivateFd::PrivateFd(bool protect) : next(active), link(protect ? &active : nullptr) {
    if (!link) {
        return;
    }
    if (next) {
        next->link = &next;
    }
    active = this;
}

PrivateFd::~PrivateFd() {
    if (!link) {
        return;
    }
    *link = next;
    if (next) {
        next->link = link;
    }
}

bool PrivateFd::contains(int fd) {
    for (auto* item = active; item; item = item->next) {
        if (item->get() == fd) {
            return true;
        }
    }
    return false;
}

void for_each_open_fd(const std::function<void(int)>& visit) {
    if (auto* directory = opendir("/dev/fd")) {
        while (const auto* entry = readdir(directory)) {
            int fd = -1;
            if (numeric_utils::parse_int_strict(entry->d_name, fd) && fd >= 0 &&
                fd != dirfd(directory)) {
                visit(fd);
            }
        }
        (void)closedir(directory);
        return;
    }
    const long limit = sysconf(_SC_OPEN_MAX);
    for (int fd = 0; fd < limit; ++fd) {
        if (fcntl(fd, F_GETFD) >= 0) {
            visit(fd);
        }
    }
}

// An inherited pipe writer can keep another stage from ever receiving EOF.
void close_unrelated(int pipe_fd, const std::vector<int>& files) {
    for_each_open_fd([&](int fd) {
        if (fd != pipe_fd && std::find(files.begin(), files.end(), fd) == files.end()) {
            (void)close(fd);
        }
    });
}

}  // namespace cjsh_filesystem
