/*
  remote_executable_checks.h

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

#ifndef CJSH_CORE_SRC_FILESYSTEM_REMOTE_EXECUTABLE_CHECKS_H
#define CJSH_CORE_SRC_FILESYSTEM_REMOTE_EXECUTABLE_CHECKS_H

#include <unistd.h>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>

#include "signal_handler.h"

namespace cjsh_filesystem {

inline bool path_is_executable(const std::filesystem::path& candidate) {
    std::error_code ec;
    const auto status = std::filesystem::status(candidate, ec);
    return !ec && std::filesystem::exists(status) && !std::filesystem::is_directory(status) &&
           ::access(candidate.c_str(), X_OK) == 0;
}

// A one-letter menu can match thousands of files. Check only requested paths.
// The worker owns no shell state and never holds the queue lock during file I/O.
class RemoteExecutableChecks {
    using Paths = std::list<std::string>;

    struct Check {
        std::optional<bool> executable;
        Paths::iterator queued;
    };

    struct Queue {
        const pid_t owner = getpid();
        std::mutex mutex;
        std::unordered_map<std::string, Check> checks;
        Paths pending;
        std::uint64_t prompt{0};
        std::atomic<bool> changed{false};
        bool running{false};

        void run() {
            std::unique_lock<std::mutex> lock(mutex);
            while (!pending.empty()) {
                const auto request = prompt;
                auto path = std::move(pending.front());
                pending.pop_front();
                checks.at(path).queued = pending.end();
                lock.unlock();
                const bool executable = path_is_executable(path);
                lock.lock();
                if (request == prompt) {
                    checks.at(path).executable = executable;
                    changed.store(true, std::memory_order_release);
                }
            }
            running = false;
        }
    };

   public:
    // A forked shell must never lock a queue that belongs to its parent.
    std::optional<bool> lookup(const std::string& path) {
        if (!queue_ || queue_->owner != getpid()) {
            queue_ = std::make_shared<Queue>();
        }
        auto& queue = *queue_;
        std::lock_guard<std::mutex> lock(queue.mutex);
        auto [it, inserted] = queue.checks.try_emplace(path);
        auto& check = it->second;
        if (inserted) {
            check.queued = queue.pending.insert(queue.pending.end(), path);
        } else if (check.queued != queue.pending.end()) {
            // A longer prefix narrows the menu. Give the remaining matches priority.
            queue.pending.splice(queue.pending.begin(), queue.pending, check.queued);
        }
        return check.executable;
    }

    // Start at most one worker for the whole editor pass, even on fast mounts.
    void start() {
        if (!queue_ || queue_->owner != getpid()) {
            return;
        }
        auto& queue = *queue_;
        std::lock_guard<std::mutex> lock(queue.mutex);
        if (!queue.running && !queue.pending.empty()) {
            try {
                auto worker = with_signals_blocked(
                    [&] { return std::thread([state = queue_] { state->run(); }); });
                worker.detach();
                queue.running = true;
            } catch (const std::system_error&) {
                // Tab and command execution still check the path directly.
            }
        }
    }

    void clear() {
        if (queue_ && queue_->owner == getpid()) {
            std::lock_guard<std::mutex> lock(queue_->mutex);
            ++queue_->prompt;
            queue_->pending.clear();
            queue_->checks.clear();
        }
    }

    bool changed() {
        return queue_ && queue_->changed.exchange(false, std::memory_order_acquire);
    }

   private:
    std::shared_ptr<Queue> queue_;
};

}  // namespace cjsh_filesystem

#endif
