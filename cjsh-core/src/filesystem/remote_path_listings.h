/*
  remote_path_listings.h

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

#ifndef CJSH_CORE_SRC_FILESYSTEM_REMOTE_PATH_LISTINGS_H
#define CJSH_CORE_SRC_FILESYSTEM_REMOTE_PATH_LISTINGS_H

#include <dirent.h>
#ifdef __linux__
#include <mntent.h>

#include <algorithm>
#include <cstdio>
#endif

#include <atomic>
#include <cerrno>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "file_snapshot.h"
#include "signal_handler.h"

namespace cjsh_filesystem {

template <typename Insert>
bool read_directory_names(const std::string& path, Insert insert) {
    DIR* dir = opendir(path.c_str());
    if (!dir) {
        return errno == ENOENT || errno == ENOTDIR;
    }
    for (;;) {
        errno = 0;
        const auto* entry = readdir(dir);
        if (!entry) {
            const bool complete = errno == 0;
            (void)closedir(dir);
            return complete;
        }
        const std::string_view name(entry->d_name);
        if (name != "." && name != "..") {
            insert(name);
        }
    }
}

// WSL can mount Windows drives anywhere. Read the mount table once without
// accessing each directory on the other side of the VM boundary.
inline bool remote_path_directory(std::string_view path) {
#ifdef __linux__
    static const auto roots = [] {
        std::vector<std::string> result;
        if (FILE* mounts = setmntent("/proc/self/mounts", "r")) {
            struct mntent entry{};
            char buffer[8192];
            while (getmntent_r(mounts, &entry, buffer, sizeof(buffer))) {
                const std::string_view type(entry.mnt_type);
                if (type == "9p" || type == "drvfs") {
                    result.emplace_back(entry.mnt_dir);
                }
            }
            (void)endmntent(mounts);
        }
        return result;
    }();
    return std::any_of(roots.begin(), roots.end(), [&](const auto& root) {
        return path.compare(0, root.size(), root) == 0 &&
               (path.size() == root.size() || path[root.size()] == '/');
    });
#else
    (void)path;
    return false;
#endif
}

class RemotePathListings {
    struct Listing {
        FileSnapshot snapshot;
        std::vector<std::string> names;
        bool complete{false};
    };
    using Listings = std::unordered_map<std::string, std::shared_ptr<const Listing>>;

    struct Scan {
        Listings directories;
        std::atomic<bool> ready{false};
        bool changed{false};

        void run() {
            for (auto& [path, previous] : directories) {
                const auto snapshot = FileSnapshot::read(path);
                if (previous && previous->complete &&
                    previous->snapshot.can_reuse_cached_data(snapshot)) {
                    continue;
                }
                auto listing = std::make_shared<Listing>();
                listing->snapshot = snapshot;
                listing->complete = read_directory_names(
                    path, [&](std::string_view name) { listing->names.emplace_back(name); });
                previous = std::move(listing);
                changed = true;
            }
            ready.store(true, std::memory_order_release);
        }
    };

   public:
    void add(std::string_view path) {
        if (remote_path_directory(path)) {
            directories_.try_emplace(std::string(path));
        }
    }

    bool active() const {
        return !directories_.empty();
    }

    bool includes(const std::string& path) const {
        return directories_.count(path) != 0;
    }

    const Listing* get(const std::string& path) const {
        return directories_.at(path).get();
    }

    void clear() {
        pending_.reset();
        directories_.clear();
    }

    // The worker owns its copies of absolute paths. It never reads shell state
    // or holds the command cache lock. A PATH change discards its result.
    bool refresh(bool prompt) {
        const bool changed = publish();
        if (!active() || (prompt && pending_)) {
            return changed;
        }
        auto scan = std::make_shared<Scan>();
        scan->directories = directories_;
        if (!prompt) {
            // Tab requires fresh names, even if the prompt scan has not finished.
            scan->run();
            pending_ = std::move(scan);
            return publish() || changed;
        }
        try {
            auto worker =
                with_signals_blocked([&] { return std::thread([scan] { scan->run(); }); });
            worker.detach();
            pending_ = std::move(scan);
        } catch (const std::system_error&) {
            // Keep the last listings if the system cannot start a thread.
        }
        return changed;
    }

    bool publish() {
        if (!pending_ || !pending_->ready.load(std::memory_order_acquire)) {
            return false;
        }
        auto scan = std::move(pending_);
        directories_ = std::move(scan->directories);
        return scan->changed;
    }

   private:
    Listings directories_;
    std::shared_ptr<Scan> pending_;
};

}  // namespace cjsh_filesystem

#endif
